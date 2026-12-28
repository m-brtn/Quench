#include "Settings.h"

#include <quench/render/Daylight.h>

#include <quench/core/Parse.h>
#include <quench/gpu/Device.h>

#include <glm/common.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace squall {

using namespace quench;

namespace {

constexpr glm::vec2 kWindDirection{0.94f, 0.34f};

weather::Settings sky(float coverage, weather::CloudType type, float precipitation, float wind, float gusts,
                      float turbulence) {
    weather::Settings s;
    s.seed = 9307;
    s.coverage = coverage;
    s.type = type;
    s.typeVariation = 0.10f;
    s.precipitation = precipitation;
    s.cirrus = 0.0f;
    s.wind = {.direction = kWindDirection, .speed = wind, .gusts = gusts, .turbulence = turbulence};
    s.featureSize = 2300.0f;
    s.cloudBase = 460.0f;
    s.cloudTop = 2850.0f;
    s.lightning = 0.0f;
    return s;
}

std::array<WeatherPreset, 6> makeWeatherPresets() {
    using weather::CloudType;
    std::array<WeatherPreset, 6> p{};
    // The court's own weather: a squall off the sea, a shower standing over the coast.
    p[0] = {.name = "Squall",
            .key = "squall",
            .settings = sky(1.0f, CloudType::Stratus, 0.48f, 21.0f, 0.95f, 0.74f),
            .shower = 0.92f,
            .poolWind = 21.0f,
            .haze = 0.021f,
            .deck = 0.10f};
    p[1] = {.name = "Thunderstorm",
            .key = "thunderstorm",
            .settings = sky(1.0f, CloudType::Cumulonimbus, 0.62f, 16.0f, 0.9f, 0.7f),
            .shower = 1.0f,
            .showerType = CloudType::Cumulonimbus,
            .poolWind = 16.0f,
            .haze = 0.017f,
            .deck = 0.07f};
    p[1].settings.cloudBase = 700.0f;
    p[1].settings.cloudTop = 9000.0f;
    // The whole sky of this preset is a storm, and a storm flashes by its area: at the rate 1 some thirty flashes a
    // minute within 25 km of the court, as many as Weather::kFlashApart lets through. At 0.016 one flashes about every
    // 28 s within 12 km, where its glow shows in the clouds, one in four minutes within 4 km, where it lights the
    // court, and the farther ones are a flicker on the horizon.
    p[1].settings.lightning = 0.016f;
    p[1].adaptation = 0.06f; // it stays the darkest of them
    p[2] = {.name = "Rain",
            .key = "rain",
            .settings = sky(1.0f, CloudType::Stratus, 0.32f, 7.0f, 0.5f, 0.4f),
            .shower = 0.5f,
            .poolWind = 7.0f,
            .haze = 0.012f,
            .deck = 0.14f};
    p[3] = {.name = "Overcast",
            .key = "overcast",
            .settings = sky(0.95f, CloudType::Stratus, 0.0f, 5.0f, 0.4f, 0.3f),
            .poolWind = 5.0f,
            .haze = 0.006f,
            .deck = 0.22f};
    p[3].settings.cloudTop = 1400.0f;
    p[4] = {.name = "Fair",
            .key = "fair",
            .settings = sky(0.32f, CloudType::Cumulus, 0.0f, 4.0f, 0.3f, 0.2f),
            .poolWind = 4.0f,
            .haze = 0.003f,
            .deck = 0.3f};
    p[4].settings.cloudBase = 1100.0f;
    p[4].settings.cloudTop = 9000.0f;
    p[4].settings.featureSize = 6000.0f;
    p[5] = {.name = "Clear",
            .key = "clear",
            .settings = sky(0.0f, CloudType::Cumulus, 0.0f, 2.0f, 0.2f, 0.1f),
            .poolWind = 2.0f,
            .haze = 0.0015f,
            .deck = 1.0f};
    p[5].settings.cirrus = 0.25f;
    return p;
}

// Most of the court's views look toward -z: the dusk glows ahead of them, the morning sun comes over the garden.
constexpr std::array<TimePreset, 4> kTimes{{
    {"Dawn", "dawn", 3.0f, 105.0f, false, 1.0f},
    {"Day", "day", 52.0f, 160.0f, false, 1.0f},
    {"Dusk", "dusk", -2.5f, 15.0f, false, 0.75f},
    {"Night", "night", 34.0f, 230.0f, true, 0.35f},
}};

} // namespace

const std::array<OptionInfo, kOptionCount>& graphicsOptions() {
    static const std::array<OptionInfo, kOptionCount> options{{
        {"upscaling",
         "Upscaling",
         {"bilinear", "spatial", "temporal", "denoised"},
         {"Bilinear", "MetalFX spatial", "MetalFX temporal", "MetalFX denoised"},
         4},
        {"shadows", "Shadows", {"low", "medium", "high"}, {"Low", "Medium", "High"}, 3},
        {"occlusion", "Ambient occlusion", {"off", "screen", "traced"}, {"Off", "Screen space", "Ray traced"}, 3},
        {"indirect", "Indirect light", {"sky", "probes"}, {"Sky", "Ray-traced probes"}, 2},
        {"reflections", "Reflections", {"sky", "screen", "traced"}, {"Sky", "Screen space", "Ray traced"}, 3},
        {"water", "Water", {"low", "medium", "high"}, {"Low", "Medium", "High"}, 3},
        {"water-reflections", "Water reflects the court", {"off", "on"}, {"Off", "On"}, 2},
        {"water-refraction", "Pool floor through the water", {"screen", "traced"}, {"Screen space", "Ray traced"}, 2},
        {"caustics", "Caustics", {"off", "on"}, {"Off", "On"}, 2},
        {"clouds", "Clouds", {"low", "medium", "high"}, {"Flat", "Volumetric", "Fine"}, 3},
        {"rain", "Rain", {"low", "medium", "high"}, {"Low", "Medium", "High"}, 3},
        {"foliage", "Palms and trees", {"low", "medium", "high", "full"}, {"Low", "Medium", "High", "Full"}, 4},
    }};
    return options;
}

FoliageDistances foliageDistances(Foliage foliage) {
    switch (foliage) {
    case Foliage::Low: return {100.0f, 32.0f};
    case Foliage::Medium: return {56.0f, 18.0f};
    case Foliage::High: return {32.0f, 10.0f};
    case Foliage::Full: break;
    }
    return {0.0f, 0.0f};
}

Graphics Graphics::with(Quality quality) const {
    Graphics g = *this;
    // Ultra: everything traced and fine; each lower level drops what costs most for what shows least.
    g[Option::Shadows] = 2;
    g[Option::Occlusion] = 2;
    g[Option::Indirect] = 1;
    g[Option::Reflections] = 2;
    g[Option::Water] = 2;
    g[Option::WaterReflections] = 1;
    g[Option::WaterRefraction] = 1;
    g[Option::Caustics] = 1;
    g[Option::Clouds] = 2;
    g[Option::Rain] = 2;
    g[Option::Foliage] = std::uint8_t(Foliage::High);
    switch (quality) {
    case Quality::Ultra: break;
    case Quality::High:
        g[Option::Occlusion] = 1;
        g[Option::Indirect] = 0;
        g[Option::Reflections] = 1;
        break;
    case Quality::Medium:
        g[Option::Occlusion] = 1;
        g[Option::Indirect] = 0;
        g[Option::Reflections] = 1;
        g[Option::Water] = 1;
        g[Option::WaterRefraction] = 0;
        g[Option::Clouds] = 1;
        g[Option::Rain] = 1;
        g[Option::Foliage] = std::uint8_t(Foliage::Medium);
        break;
    case Quality::Low:
        g[Option::Shadows] = 0;
        g[Option::Occlusion] = 0;
        g[Option::Indirect] = 0;
        g[Option::Reflections] = 0;
        g[Option::Water] = 0;
        g[Option::WaterRefraction] = 0;
        g[Option::Clouds] = 0;
        g[Option::Rain] = 0;
        g[Option::Foliage] = std::uint8_t(Foliage::Low);
        break;
    }
    return g;
}

std::optional<Quality> Graphics::quality() const {
    for (std::size_t q = 0; q < kQualityKeys.size(); ++q)
        if (with(Quality(q)) == *this) return Quality(q);
    return std::nullopt;
}

Graphics preset(Quality quality, float renderScale) {
    Graphics g;
    g.renderScale = std::clamp(renderScale, 0.25f, 1.0f);
    return g.with(quality);
}

render::RenderSettings renderSettings(const Graphics& g) {
    render::RenderSettings s;
    s.skyCubeFacesPerFrame = 2;
    s.waterWakes = false;
    s.screenSpaceFallbacks = true;
    s.occlusionRadius = 2.6f;
    s.occlusionRays = 3;
    s.probeSpacing = 2.35f;
    s.probeCascades = 2;
    s.probeRelocation = true;
    s.probeUpdatePeriod = 4;
    s.reflectionRoughness = 0.49f;
    s.sharpen = 0.03f;
    s.toneCurve = render::ToneCurve::Aces;
    s.vignette = 0.10f;
    s.bloomStrength = 0.035f;
    s.renderScale = std::clamp(g.renderScale, 0.25f, 1.0f);
    constexpr std::array upscalers{render::Upscaling::Bilinear, render::Upscaling::Spatial, render::Upscaling::Temporal,
                                   render::Upscaling::TemporalDenoised};
    s.upscaling = upscalers[std::min<std::size_t>(g[Option::Upscaling], upscalers.size() - 1)];
    switch (g[Option::Shadows]) {
    case 0:
        s.shadowCascades = 2;
        s.shadowMapSize = 1024;
        s.shadowFilter = 1;
        break;
    case 1: s.shadowMapSize = 1024; break;
    default: break; // 3 cascades of 2048, twelve taps
    }
    constexpr std::array occlusion{render::AmbientOcclusion::None, render::AmbientOcclusion::ScreenSpace,
                                   render::AmbientOcclusion::RayTraced};
    s.ambientOcclusion = occlusion[std::min<std::size_t>(g[Option::Occlusion], 2)];
    s.indirectLight = g[Option::Indirect] > 0 ? render::IndirectLight::Probes : render::IndirectLight::Sky;
    constexpr std::array reflections{render::Reflections::Sky, render::Reflections::ScreenSpace,
                                     render::Reflections::RayTraced};
    s.reflections = reflections[std::min<std::size_t>(g[Option::Reflections], 2)];
    s.water = render::Water(1 + std::min<int>(g[Option::Water], 2));
    s.waterReflections = g[Option::WaterReflections] > 0;
    s.waterRefraction =
        g[Option::WaterRefraction] > 0 ? render::WaterRefraction::RayTraced : render::WaterRefraction::Screen;
    s.waterCaustics = g[Option::Caustics] > 0;
    s.clouds = g[Option::Clouds] == 0 ? render::Clouds::Layer : render::Clouds::Volumetric;
    s.cloudSteps = g[Option::Clouds] >= 2 ? 80 : 32;
    s.rain = render::Rain(1 + std::min<int>(g[Option::Rain], 2));
    return s;
}

Result<void> setOption(Graphics& graphics, std::string_view key, std::string_view value) {
    const auto& options = graphicsOptions();
    for (std::size_t o = 0; o < options.size(); ++o) {
        if (key != options[o].key) continue;
        for (std::uint8_t c = 0; c < options[o].count; ++c)
            if (value == options[o].keys[c]) {
                graphics.choice[o] = c;
                return {};
            }
        return Error{std::format("graphics option {}: no value '{}'", key, value)};
    }
    return Error{std::format("no graphics option '{}'", key)};
}

std::string describe(const Graphics& graphics) {
    std::string out;
    const auto& options = graphicsOptions();
    for (std::size_t o = 0; o < options.size(); ++o) {
        if (!out.empty()) out += ',';
        out += std::format("{}={}", options[o].key, options[o].keys[graphics.choice[o]]);
    }
    return out;
}

bool available(Option option, std::uint8_t choice, const gpu::Caps& caps) {
    switch (option) {
    case Option::Upscaling:
        return choice == 0 || (choice == 1 && caps.spatialUpscaling) || (choice == 2 && caps.temporalUpscaling) ||
               (choice == 3 && caps.denoisedUpscaling && caps.rayTracing);
    case Option::Occlusion:
    case Option::Reflections: return choice < 2 || caps.rayTracing;
    case Option::Indirect:
    case Option::WaterRefraction: return choice == 0 || caps.rayTracing;
    default: return true;
    }
}

const std::array<WeatherPreset, 6>& weatherPresets() {
    static const std::array<WeatherPreset, 6> presets = makeWeatherPresets();
    return presets;
}

const std::array<TimePreset, 4>& timePresets() { return kTimes; }

Lighting lighting(const TimePreset& time, const WeatherPreset& weather) {
    const glm::vec3 toward = render::skyDirection(time.elevation, time.azimuth);
    // At night the scene's sun is the moon, over the palette of a sun far under the horizon.
    render::Daylight day = render::daylightFor(time.night ? render::skyDirection(-18.0f, time.azimuth) : toward);
    render::Environment& e = day.environment;
    if (time.night) {
        day.sunColor = glm::vec3(0.075f, 0.095f, 0.14f);
        e.sunDisc = glm::vec3(1.5f, 1.65f, 1.9f);
        e.sunAngularRadius = glm::radians(0.8f);
        e.sunGlow = glm::vec3(0.01f, 0.013f, 0.02f);
    }
    // Spray and mist hang over the paving and thin out above the palms.
    e.fogDensity = weather.haze;
    e.fogBaseHeight = 2.0f;
    e.fogFalloff = 0.027f;
    e.fogSunScatter = 0.18f;
    e.whiteBalance = {0.97f, 1.02f};
    // The camera opens up under the clouds by what their deck takes of the light above it (the renderer greys the
    // sky's light toward that as the cover closes), not all the way: a storm stays darker than a clear evening.
    const float closing = std::pow(std::clamp(weather.settings.coverage, 0.0f, 1.0f), 1.2f);
    const float passed = glm::mix(1.0f, weather.deck, closing);
    e.exposure *= std::pow(1.0f / passed, 0.8f) * time.brightness;
    // The mist is lit by what comes through the clouds (the renderer greys its colour as the cover closes).
    e.fogColor *= passed;
    Lighting out;
    out.environment = e;
    // A closed deck lets hardly any of the sun through. The renderer's clouds pass more of it (their shadow and the
    // sunlit bases): with the camera opened up for the deck's light, a squall or an overcast day came out white.
    out.sun = {.type = render::LightType::Directional,
               .color = day.sunColor,
               .intensity = glm::mix(1.0f, 0.05f, closing),
               .direction = -toward};
    return out;
}

namespace {

// The start options that take a value.
constexpr std::array<std::string_view, 6> kValueOptions{"--quality", "--render-scale", "--graphics",
                                                        "--weather", "--time",         "--shot"};

} // namespace

Result<StartOptions> parseStartOptions(std::span<const std::string_view> args) {
    StartOptions options;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view name = args[i];
        if (name == "--help") {
            options.help = true;
            continue;
        }
        if (name == "--menu") {
            options.menu = true;
            continue;
        }
        if (std::find(kValueOptions.begin(), kValueOptions.end(), name) == kValueOptions.end())
            return Error{std::format("unknown Serein Baths option '{}'", name)};
        if (i + 1 >= args.size()) return Error{std::format("{} needs a value", name)};
        const std::string_view value = args[++i];
        const auto bad = [&] {
            return Error{std::format("{}: cannot read '{}' (--help lists the values)", name, value)};
        };
        if (name == "--quality") {
            const auto found = std::find(kQualityKeys.begin(), kQualityKeys.end(), value);
            if (found == kQualityKeys.end()) return bad();
            options.quality = Quality(found - kQualityKeys.begin());
        } else if (name == "--render-scale") {
            const std::optional<double> scale = parseDouble(value);
            if (!scale || *scale < 0.25 || *scale > 1.0) return bad();
            options.renderScale = float(*scale);
        } else if (name == "--graphics") {
            // key=value pairs, joined by commas: each checked here, applied over the quality level
            Graphics check;
            for (std::size_t from = 0; from <= value.size();) {
                const std::size_t comma = std::min(value.find(',', from), value.size());
                const std::string_view pair = value.substr(from, comma - from);
                from = comma + 1;
                if (pair.empty()) continue;
                const std::size_t eq = pair.find('=');
                if (eq == std::string_view::npos) return bad();
                const std::string_view key = pair.substr(0, eq), choice = pair.substr(eq + 1);
                if (Result<void> set = setOption(check, key, choice); !set)
                    return Error{std::format("--graphics: {}", set.error())};
                options.graphics.emplace_back(key, choice);
            }
        } else if (name == "--weather") {
            const auto found = findPreset(weatherPresets(), value);
            if (!found) return bad();
            options.weather = *found;
        } else if (name == "--time") {
            const auto found = findPreset(timePresets(), value);
            if (!found) return bad();
            options.time = *found;
        } else {
            const std::optional<double> shot = parseDouble(value);
            if (!shot || *shot < 1.0 || *shot > double(kShotCount) || *shot != std::floor(*shot)) return bad();
            options.shot = std::size_t(*shot) - 1;
        }
    }
    return options;
}

std::vector<std::string> relaunchArguments(std::span<const std::string> old, std::string_view backend,
                                           const StartOptions& now, const Graphics& graphics) {
    std::vector<std::string> args;
    for (std::size_t i = 0; i < old.size(); ++i) {
        const std::string_view arg = old[i];
        if (arg == "--gpu-backend" ||
            std::find(kValueOptions.begin(), kValueOptions.end(), arg) != kValueOptions.end()) {
            ++i; // and its value
            continue;
        }
        if (arg.starts_with("--gpu-backend=") || arg == "--menu") continue;
        args.emplace_back(arg);
    }
    const auto add = [&](std::string_view name, std::string_view value) {
        args.emplace_back(name);
        args.emplace_back(value);
    };
    add("--gpu-backend", backend);
    if (now.quality) add("--quality", kQualityKeys[std::size_t(*now.quality)]);
    if (now.renderScale) add("--render-scale", std::format("{:.2f}", *now.renderScale));
    add("--graphics", describe(graphics));
    add("--weather", weatherPresets()[now.weather].key);
    add("--time", timePresets()[now.time].key);
    add("--shot", std::to_string(now.shot + 1));
    if (now.menu) args.emplace_back("--menu");
    return args;
}

} // namespace squall
