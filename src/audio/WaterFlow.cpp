#include <quench/audio/WaterFlow.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace quench::audio {
namespace {
static_assert(std::atomic<float>::is_always_lock_free);
constexpr float rate = 48000.f;
float unit(float v) { return std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f; }
float decay(float seconds) { return std::exp(-1.f / (rate * seconds)); }
float low(float& state, float x, float coefficient) {
    state += coefficient * (x - state);
    if (std::abs(state) < 1e-18f) state = 0.f;
    return state;
}
} // namespace

struct WaterFlow::State {
    std::uint32_t seed;
    float streamGain, sprayGain, span, inverseSpeed, bodyRate, slapDecay, sprayDecay, washDecay;
    float slap = 0, spray = 0, wash = 0, onset = 0, billow = 0, fall = 0;
    float bass = 0, mid = 0, high = 0, dc = 0, variation = 0;
    Texture texture;
    float softened = 0;
    // Short, overlapping pressure ripples from breaking sheets. Separate
    // from the longer, pitched bubble tails and their random sequence.
    struct Ripple {
        float x = 0, y = 0, step = 0, damping = 0;
        float tick(float impulse) {
            if (impulse == 0.f && std::abs(x) + std::abs(y) < 1e-12f) return 0.f;
            y += impulse;
            x += step * y;
            y -= step * x;
            x *= damping;
            y *= damping;
            return x;
        }
    };
    Ripple sheetLow, sheetHigh, hull;
    float pressure = 0, film = 0;
    float run = 0, chop = 0, surge = 0, foam = 0, colour = 0;
    // Small air cavities ring after the initial sheet breaks. Each mode
    // rises slightly in pitch as the bubble contracts.
    struct Bubble {
        float x = 0, y = 0, step = 0, target = 0, damping = 0;
    };
    std::array<Bubble, 6> bubbles{};
    unsigned next = 0;

    float random() {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return float(seed >> 8) * (1.f / 16777216.f);
    }

    State(float size, std::uint32_t id, float gain, float sprayLevel, Texture kind)
        : seed(id ? id : 1u), streamGain(unit(gain)), sprayGain(unit(sprayLevel)), texture(kind) {
        const float scale = 1.15f - .5f * unit(size);
        sheetLow.step = .059f * scale;
        sheetLow.damping = decay(.0031f);
        sheetHigh.step = .133f * scale;
        sheetHigh.damping = decay(.0014f);
        span = unit(size);
        hull.step = (6.2831853f / rate) * (116.f - 52.f * span);
        hull.damping = decay(.045f + .036f * span);
        const float duration = (.83f + .59f * span) * (.91f + .18f * random());
        inverseSpeed = 1.f / (24.f - 16.f * span);
        bodyRate = .044f - .029f * span;
        slapDecay = decay(.035f * duration);
        sprayDecay = decay(.113f * duration);
        washDecay = decay(.208f * duration);
    }

    float sample(float speed, float activity) {
        low(run, speed, .00041f);
        low(chop, activity, .00034f);
        const float n = random() * 2.f - 1.f;
        const float body = low(bass, n, bodyRate);
        const float deep = body - low(dc, body, .006f);
        const float sheet = low(mid, n, .15f) - body;
        const float mist = low(high, n, .63f) - mid;
        const float swell = std::clamp(1.f + 19.f * low(variation, random() * 2.f - 1.f, .00067f), .22f, 1.65f);
        // A broad surge feeds a faster, brighter sheet sliding along the hull.
        // Aerated wash builds and subsides more slowly than the water pressure.
        low(surge, random() * 2.f - 1.f, .000115f);
        const float pulse = std::clamp(1.f + 54.f * surge, .32f, 1.65f);
        const float flow = streamGain * (.78f * run + .38f * chop) * pulse;
        low(foam, flow, flow > foam ? .00019f : .000086f);
        low(onset, slap, .013f);
        low(billow, spray, .00084f);
        low(fall, wash, .00024f);
        // In rolling water most audible bubbles follow a breaking crest.
        // Steady foam contributes only occasional, low-energy cavities.
        const float tail = texture == Texture::Rolling ? .68f * fall + .055f * foam : fall + .64f * foam;
        if (random() < .012f * tail) {
            auto& b = bubbles[next++ % bubbles.size()];
            const float pitch = random();
            b.step = .042f + .34f * pitch * pitch;
            b.target = b.step * (1.07f + .23f * random());
            b.damping = .9984f - .003f * pitch;
            b.x = 0;
            b.y = (.045f + .195f * random()) * std::sqrt(std::min(1.f, tail));
        }
        float drops = 0;
        for (auto& b : bubbles) {
            if (std::abs(b.x) + std::abs(b.y) < .00001f) continue;
            low(b.step, b.target, .002f);
            b.x += b.step * b.y;
            b.y -= b.step * b.x;
            b.x *= b.damping;
            b.y *= b.damping;
            drops += b.x;
        }
        float water;
        if (texture == Texture::Rolling) {
            // Rare excursions excite different bands at different times. The
            // low pressure follows wave entry, the falling sheet feeds the spray.
            const float impact = sprayGain * (.55f * onset + .35f * billow + .46f * fall);
            const float drive = .48f * flow + .52f * foam + impact;
            const float impulse = std::copysign(std::max(0.f, std::abs(n) - .975f), n);
            const float fine = std::copysign(std::max(0.f, .025f - std::abs(n)), n);
            const float ripple = sheetLow.tick(impulse * drive) + .62f * sheetHigh.tick(fine * drive * swell);
            const float bed = deep * (2.1f * flow + 3.4f * onset + 1.48f * fall);
            const float surface = (.60f * sheet + (.07f + .16f * run) * mist) * (foam + .55f * impact);
            water = low(pressure, bed, .075f) + 2.2f * ripple + low(film, surface, .16f + .29f * run) + hull.tick(0.f);
        } else {
            const float hit = onset * (3.4f * deep + sprayGain * (.69f * sheet + .21f * mist));
            const float hiss = sprayGain * billow * (.79f * sheet + .42f * mist);
            const float roll = fall * (1.48f * deep + sprayGain * (.58f * sheet + .09f * mist));
            const float rush = low(colour, n, .065f + .17f * run + .09f * chop) - body;
            const float stream =
                flow * (1.64f * deep + .39f * rush) + swell * foam * (.32f * sheet + (.045f + .135f * run) * mist);
            water = stream + hit + swell * (hiss + roll);
        }
        const float x = water + drops;
        slap = slap > 1e-8f ? slap * slapDecay : 0.f;
        spray = spray > 1e-8f ? spray * sprayDecay : 0.f;
        wash = wash > 1e-8f ? wash * washDecay : 0.f;
        const float smooth = low(softened, x, .88f);
        return smooth / (1.f + 1.05f * std::abs(smooth));
    }
};

WaterFlow::WaterFlow(float size, std::uint32_t seed, float streamGain, float sprayGain, Texture texture)
    : Generator({.channels = 1, .sampleRate = 48000}),
      m_state(std::make_unique<State>(size, seed, streamGain, sprayGain, texture)) {}
WaterFlow::~WaterFlow() = default;

void WaterFlow::setFlow(float speed, float agitation) {
    const float run = unit(std::abs(speed) * m_state->inverseSpeed);
    const float hull = 3.f * m_state->span;
    m_speed.store(run * (1.f + hull) / (1.f + hull * run), std::memory_order_relaxed);
    m_agitation.store(unit(agitation), std::memory_order_relaxed);
}

void WaterFlow::splash(float strength) {
    const float value = unit(strength);
    float old = m_hit.load(std::memory_order_relaxed);
    while (old < value && !m_hit.compare_exchange_weak(old, value, std::memory_order_relaxed)) {}
}

std::uint32_t WaterFlow::generate(float* out, std::uint32_t frames) {
    if (!frames) return 0;
    auto& s = *m_state;
    const float speed = m_speed.load(std::memory_order_relaxed);
    const float activity = m_agitation.load(std::memory_order_relaxed);
    const float hit = m_hit.exchange(0.f, std::memory_order_relaxed);
    // Inject momentum once per measured wave entry. Let the hull ring
    // through subsequent audio blocks without retriggering on steady flow.
    if (s.texture == Texture::Rolling && hit > 0.f) s.hull.y += .48f * hit * (.12f + .88f * s.run);
    s.slap = std::max(s.slap, hit);
    s.spray = std::max(s.spray, hit);
    s.wash = std::max(s.wash, hit);
    for (std::uint32_t i = 0; i < frames; ++i) out[i] = s.sample(speed, activity);
    return frames;
}
} // namespace quench::audio
