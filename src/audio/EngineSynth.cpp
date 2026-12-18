#include <quench/audio/EngineSynth.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace quench::audio {
namespace {

static_assert(std::atomic<float>::is_always_lock_free);
constexpr float rate = 48000.f;
constexpr float tau = 2.f * std::numbers::pi_v<float>;

float bounded(float v, float hi) { return std::isfinite(v) ? std::clamp(v, 0.f, hi) : 0.f; }

// Bandpass from a trapezoidal state variable filter. The gain at the centre is one.
struct Band {
    float g, k, a, ic1 = 0, ic2 = 0;
    Band(float hz, float q) : g(std::tan(.5f * tau * hz / rate)), k(1.f / q), a(1.f / (1.f + g * (g + k))) {}
    float operator()(float in) {
        const float band = a * (ic1 + g * (in - ic2));
        const float low = ic2 + g * band;
        ic1 = 2.f * band - ic1;
        ic2 = 2.f * low - ic2;
        return k * band;
    }
};

float follow(float& value, float target, float coeff) {
    value += coeff * (target - value);
    return value;
}

} // namespace

struct EngineSynth::State {
    bool marine, directFour;
    unsigned cylinders, blades, secondary;
    float rated, propRated, response, washGain, resonance, presence;
    std::uint32_t seed;
    Band exhaust, body, intake, mechanical, breeze, spray, wash;
    // One pulse per firing with a broader, delayed pressure return. The shape
    // stays periodic at the seam. No transcendental functions on the mix thread.
    static constexpr int size = 2048;
    std::array<float, size + 1> pulse{}, sine{};
    std::array<float, 16> balance{};
    float smoothing = .88f;
    struct Stern {
        float pitch = 0, exhaust = 0, immersed = 1, slip = 0;
        float washPhase = 0, exhaustPhase = 0, exhaustLow = 0;
        float rateScale = 1.f, modulation = .10f;
        float brown = 0, mid = 0, slow = 0, film = 0, froth = 0;
        Band burble{176.f, 1.15f};

        // Use the blade phase from the mechanical drive, but give the water
        // its own memory. Entrained air persists for a moment after lift-off.
        float sample(const std::array<float, size + 1>& table, float n, float drift, float speed, float drive,
                     float load, float blade, float pulse, float power) {
            const float run = std::min(1.f, speed / 12.f);
            const float churn = immersed * drive * (.3f + .7f * load) * (.28f + 1.72f * slip);
            follow(froth, churn, churn > froth ? .00065f : .000115f);
            // Change the next surge at a zero crossing. This keeps the wash
            // continuous without locking it to a metronome at cruising speed.
            washPhase += (.55f + 1.85f * run) * rateScale / rate;
            if (washPhase >= 1.f) {
                washPhase -= 1.f;
                rateScale = .96f + .32f * n;
                modulation = .055f + .09f * std::abs(drift);
            }
            const float surge = modulation * read(table, washPhase) + .09f * drift;
            // A bank of low passes approximates pink noise over the wash band.
            const float pink =
                .17f * n + .40f * follow(mid, n, .22f) + .72f * follow(brown, n, .051f) + 1.4f * follow(slow, n, .007f);
            const float cutoff = (.039f + .29f * run + .084f * froth) * (1.f + .75f * surge);
            const float texture = follow(film, pink, cutoff) - slow;
            const float wake = immersed * std::min(1.f, speed / 7.f);
            const float intensity = .75f * wake + 1.14f * froth * (1.f + .21f * blade);
            return texture * intensity * (1.f + surge + .13f * pulse) * (1.f - .12f * power * load);
        }
    } stern;
    float rear = 0, softened = 0;
    float crank = 0, prop = 0, rpm = 0, shaft = 0, load = 0, air = 0, water = 0, cabin = 0;
    float jitter = 0, torque = 0, cycleGain = 1, swell = 0, enclosure = 0, dc = 0;
    Band rumble{69.f, 1.08f}, manifold{161.f, 1.3f}, hiss{1260.f, .86f};
    Band hull{68.f, 1.32f}, engineRoom{129.f, 1.15f}, outlet{265.f, 1.45f};
    float muffled = 0;
    unsigned cylinder = 0;
    bool started = false;

    float noise() {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return static_cast<float>(seed >> 8) * (1.f / 8388608.f) - 1.f;
    }

    explicit State(EngineProfile p)
        : marine(p.type == EngineProfile::Type::Marine), cylinders(std::clamp(p.cylinders, 1u, 16u)),
          blades(std::clamp(p.blades, 1u, 8u)), secondary(std::min(p.secondaryBlades, 8u)),
          rated(std::max(100.f, bounded(p.ratedRpm, 12000.f))), propRated(bounded(p.ratedPropRpm, 12000.f)),
          response(bounded(p.rpmResponse, 5.f)), washGain(bounded(p.washGain, 1.f)),
          resonance(marine ? bounded(p.hullResonance, 1.f) : 0.f),
          presence(marine ? bounded(p.exhaustPresence, 1.f) : 0.f), seed(p.seed ? p.seed : 1u),
          exhaust(marine ? 91.f : 132.f, 1.35f), body(marine ? 57.f : 89.f, 1.5f), intake(marine ? 245.f : 376.f, 1.6f),
          mechanical(marine ? 830.f : 1240.f, 1.25f), breeze(410.f, .72f), spray(3100.f, .85f), wash(720.f, .9f) {
        if (marine) {
            stern.pitch = bounded(p.propPitch, 20.f);
            stern.exhaust = bounded(p.wetExhaust, 1.f);
        }
        if (std::isfinite(p.lowPassHz) && p.lowPassHz > 0.f)
            smoothing = -std::expm1(-tau * std::clamp(p.lowPassHz, 20.f, .5f * rate) / rate);
        if (propRated == 0) propRated = marine ? 310.f : rated;
        response = response > 0 ? -std::expm1(-1.f / (rate * response)) : (marine ? .000035f : .0006f);
        for (auto& gain : balance) gain = 1.f + .13f * noise();
        prop = .5f + .49f * noise();
        rear = 1.f - prop;
        stern.washPhase = rear;
        stern.exhaustPhase = prop;
        directFour = !marine && cylinders == 4 && blades == 2 && !secondary && propRated == rated;
        if (directFour) prop = 0.f;
        float average = 0;
        for (int i = 0; i < size; ++i) {
            const float t = float(i) / size;
            sine[i] = std::sin(tau * t);
            const float edge = marine ? 34.f : 24.f;
            const float x = edge * t;
            pulse[i] = x * std::exp(1.f - x) - .34f * std::sin(tau * t) * std::exp(-3.f * t);
            average += pulse[i];
        }
        for (int i = 0; i < size; ++i) pulse[i] -= average / size;
        pulse[size] = pulse[0];
        sine[size] = sine[0];
    }

    static float read(const std::array<float, size + 1>& table, float phase) {
        const float u = phase * size;
        const int i = int(u);
        return table[i] + (u - float(i)) * (table[i + 1] - table[i]);
    }

    // Orders are counted over two crank revolutions. Preserve phase at each firing
    // and during camera changes. The airframe bands stay fixed as the orders sweep.
    Band panel{133.f, 3.2f}, window{490.f, 3.8f}, vents{2650.f, .75f};
    float pistonSample(float motor, float blade, float drive, float power, float level, float rush, float airFlow,
                       float drift, float scatter, float waterNoise) {
        const float cycle = .25f * (float(cylinder) + crank);
        const auto order = [&](float multiple) {
            const float phase = multiple * cycle;
            return read(sine, phase - float(int(phase)));
        };
        const float turn = order(2.f);
        const float third = order(6.f);
        const float uneven = order(5.f);
        const float bladeLoad = drive * (.48f + .52f * load);
        const float buffeting = 1.f + .29f * drift;
        const float washAir = bladeLoad * (.46f * rush + .085f * hiss(scatter)) * (1.f + .46f * blade);
        const float slipstream = airFlow * airFlow * (.62f * rush + .065f * scatter);
        const float airNoise = buffeting * (washAir + slipstream);
        const float propeller =
            bladeLoad * ((.29f + .16f * drive) * blade + (.056f + .1f * drive) * (2.f * blade * blade - 1.f));
        const float combustion =
            (.65f - .41f * power) * motor + level * (.065f * turn + .047f * third + .034f * uneven);
        const float exterior = combustion + propeller + airNoise + waterNoise;

        // A second transmission path through the mounts and glazing. The cabin
        // favours different orders from the two-blade propeller heard outside.
        const float mounts = level * ((.13f + .076f * power) * third + (.086f + .046f * drift) * order(7.f) +
                                      .062f * uneven + .092f * turn + .058f * order(12.f) + .048f * order(22.f));
        const float vibration = mounts + .55f * panel(mounts + airNoise) + .54f * window(motor + airNoise);
        const float transmitted = .23f * motor + .23f * propeller + .98f * airNoise + .52f * waterNoise;
        const float ventilation = (.052f * bladeLoad + .14f * airFlow) * buffeting * vents(scatter);
        const float interior = vibration + ventilation + follow(enclosure, transmitted, .22f);
        return exterior + cabin * (interior - exterior);
    }

    float sample(const EngineInput& target) {
        // Smooth across game frames and audio blocks, including hard cuts from the map.
        follow(rpm, target.rpm, response);
        follow(shaft, std::abs(target.propRpm), directFour ? response : (marine ? .00012f : .0006f));
        follow(load, target.load, .0005f);
        follow(air, target.airSpeed, .00025f);
        follow(water, std::abs(target.waterSpeed), .00048f);
        follow(cabin, target.cabin, .00045f);
        const float power = std::min(1.f, rpm / rated);
        const float ignition = std::min(1.f, rpm / 380.f);
        // Fire once per cylinder per two turns. Combustion fluctuates from
        // cycle to cycle and each cylinder has a slightly different strength.
        follow(jitter, directFour ? ignition * torque : torque, .002f);
        crank += rpm * float(cylinders) / (120.f * rate) * (1.f + jitter);
        if (crank >= 1.f) {
            crank -= 1.f;
            cylinder = (cylinder + 1) % cylinders;
            torque = (marine ? .038f : .023f - .014f * power) * noise();
            cycleGain = balance[cylinder] * (1.f + (marine ? .31f : .14f) * noise());
        }
        const float pressure = read(pulse, crank) * cycleGain;
        const float scatter = noise();
        // Alternating banks feed the wet exhaust at different levels. The
        // water jacket damps upper harmonics and adds a turbulent low end.
        const float bank = (cylinder & 1u) ? .55f : 1.45f;
        const float gas = marine ? .72f * bank * pressure + scatter * (.16f + .33f * std::abs(pressure))
                                 : pressure + scatter * (.09f + .29f * std::abs(pressure));
        const float low = body(gas);
        const float pipe = exhaust(gas);
        const float throat = intake(gas);
        const float knock = mechanical(gas);
        const float level = ignition * (.49f + .29f * power + .43f * load);
        float motor = level * (marine ? 1.65f * low + .94f * pipe + .42f * throat + .11f * knock +
                                            1.91f * rumble(scatter) + .54f * manifold(scatter)
                                      : 1.42f * low + 1.03f * pipe + (.34f + .46f * load) * throat + .11f * knock +
                                            .12f * pressure);
        if (resonance > 0.f) {
            // The structure responds to firing impulses. Pass the wet exhaust
            // through a broad low pass and retain some direct mechanical sound.
            const float transfer = 1.75f * hull(gas) + .80f * engineRoom(gas);
            const float enclosed = follow(muffled, motor, .045f);
            motor += resonance * (.84f * (enclosed - motor) + level * transfer);
        }
        if (presence > 0.f) {
            // A half-period return reinforces even firing harmonics as load rises.
            // Use crank phase so both exhaust paths track the same speed fluctuations.
            const float phase = crank + .5f;
            const float paired = pressure + cycleGain * read(pulse, phase >= 1.f ? phase - 1.f : phase);
            const float direct = outlet(paired);
            const float mix = presence * load * std::min(1.f, power * 1.45f);
            motor += mix * (1.55f * level * direct - .38f * motor);
        }
        // Blade passages follow the shaft even when geared down or freewheeling.
        // On a direct drive the same torque variation reaches the propeller.
        // Keep its own phase so an unpowered, windmilling prop can still turn.
        prop += shaft * float(blades) / (60.f * rate) * (directFour ? 1.f + jitter : 1.f);
        if (prop >= 1.f) prop -= 1.f;
        float blade = read(sine, prop);
        if (secondary) {
            rear += shaft * float(secondary) / (60.f * rate);
            if (rear >= 1.f) rear -= 1.f;
            // Opposing rotation, with the smaller aft rotor contributing less.
            blade = .78f * blade - .59f * read(sine, rear);
        }
        const float drive = std::min(1.f, shaft / propRated);
        const float rush = breeze(noise());
        const float airFlow = std::min(air / 60.f, 1.f);
        const float n = noise();
        follow(swell, n, .00018f);
        const float drift = std::clamp(34.f * swell, -1.f, 1.f);
        follow(stern.immersed, target.propImmersion, .0007f);
        float exhaustPulse = 0.f;
        if (stern.exhaust > 0.f) {
            // Irregular low-rate exhaust pulses fade as water strips the gas
            // away. Keep a direct path so the firing tone is never gated.
            const float wet = stern.exhaust * stern.immersed * (1.f - std::min(1.f, water / 5.f)) * (1.f - load);
            stern.exhaustPhase += (9.5f + 4.f * power + 1.4f * drift) / rate;
            if (stern.exhaustPhase >= 1.f) stern.exhaustPhase -= 1.f;
            exhaustPulse = wet * ignition * read(sine, stern.exhaustPhase);
            const float lowMotor = follow(stern.exhaustLow, motor, .056f);
            motor += .32f * wet * (lowMotor - motor) + .085f * exhaustPulse * lowMotor +
                     (.30f * wet * ignition + .21f * exhaustPulse) * stern.burble(scatter);
        }
        float rotor = 0.f, waterNoise;
        if (stern.pitch > 0.f) {
            const float advance = shaft * stern.pitch / 60.f;
            const float axial = target.propRpm < 0.f ? -target.waterSpeed : target.waterSpeed;
            const float slip = std::clamp((advance - axial) / std::max(.25f, advance), 0.f, 1.f);
            follow(stern.slip, slip, .0004f);
            rotor = .079f * drive * (.35f + .65f * load) * blade;
            waterNoise = washGain * stern.sample(sine, n, drift, water, drive, load, blade, exhaustPulse, power);
        } else {
            if (!directFour) {
                rotor =
                    drive * (.35f + .65f * load) *
                    (marine ? .079f * blade + washGain * (.47f * rush * (1.f + .22f * blade) + .085f * hiss(scatter))
                            : .23f * blade + .095f * (2.f * blade * blade - 1.f) + 1.08f * rush * (1.f + .69f * blade));
            }
            const float wet = std::min(1.f, water / (marine ? 6.f : 28.f));
            const float foam = (.72f * wash(n) + .21f * spray(n)) * (1.f + std::clamp(16.f * swell, -.52f, .52f));
            waterNoise = washGain * wet * foam;
        }
        float signal;
        if (directFour) {
            signal = pistonSample(motor, blade, drive, power, level, rush, airFlow, drift, scatter, waterNoise);
        } else {
            const float outside = motor + rotor + .56f * airFlow * airFlow * rush + waterNoise;
            const float inside = follow(enclosure, outside, .052f);
            signal = outside + cabin * (.82f * inside - outside);
        }
        const float ac = signal - follow(dc, signal, .0024f);
        // Gently round short, bright transients while keeping the low engine orders.
        const float smooth = follow(softened, ac, smoothing);
        return .92f * smooth / (1.f + .99f * std::abs(smooth));
    }
};

EngineSynth::EngineSynth(EngineProfile profile)
    : Generator({.channels = 1, .sampleRate = 48000}), m_state(std::make_unique<State>(profile)) {}
EngineSynth::~EngineSynth() = default;

void EngineSynth::setInput(const EngineInput& input) {
    m_rpm.store(bounded(input.rpm, 12000.f), std::memory_order_relaxed);
    m_load.store(bounded(input.load, 1.f), std::memory_order_relaxed);
    m_prop.store(std::copysign(bounded(std::abs(input.propRpm), 12000.f), input.propRpm), std::memory_order_relaxed);
    m_air.store(bounded(std::abs(input.airSpeed), 200.f), std::memory_order_relaxed);
    m_immersion.store(bounded(input.propImmersion, 1.f), std::memory_order_relaxed);
    m_water.store(std::copysign(bounded(std::abs(input.waterSpeed), 100.f), input.waterSpeed),
                  std::memory_order_relaxed);
    m_cabin.store(bounded(input.cabin, 1.f), std::memory_order_relaxed);
}

std::uint32_t EngineSynth::generate(float* out, std::uint32_t frames) {
    const EngineInput input{m_rpm.load(std::memory_order_relaxed),      m_load.load(std::memory_order_relaxed),
                            m_prop.load(std::memory_order_relaxed),     m_air.load(std::memory_order_relaxed),
                            m_water.load(std::memory_order_relaxed),    m_cabin.load(std::memory_order_relaxed),
                            m_immersion.load(std::memory_order_relaxed)};
    State& s = *m_state;
    if (!s.started && frames) {
        s.rpm = input.rpm;
        s.shaft = std::abs(input.propRpm);
        s.stern.immersed = input.propImmersion;
        s.started = true;
    }
    for (std::uint32_t i = 0; i < frames; ++i) out[i] = s.sample(input);
    return frames;
}

} // namespace quench::audio
