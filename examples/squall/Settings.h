#pragma once

#include <quench/core/Result.h>
#include <quench/gpu/Device.h>
#include <quench/render/Renderer.h>
#include <quench/render/Scene.h>
#include <quench/weather/Weather.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace squall {

// The menu's choices: how the court is drawn, what the weather does and when the day is.
enum class Quality : std::uint8_t { Low, Medium, High, Ultra };
inline constexpr std::array<const char*, 4> kQualityNames{"Low", "Medium", "High", "Ultra"};
inline constexpr std::array<const char*, 4> kQualityKeys{"low", "medium", "high", "ultra"};

// The graphics options, each a choice of its own in the menu (Graphics::choice). A quality level sets all of them
// but the upscaling; Upscaling and the render scale are the resolution, kept across quality levels.
enum class Option : std::uint8_t {
    Upscaling,        // bilinear, MetalFX spatial, temporal or temporal with its denoiser (where the device has them)
    Shadows,          // the sun's shadow maps: 2 cascades of 1024, 3 of 1024, 3 of 2048
    Occlusion,        // ambient occlusion: off, screen space, ray traced
    Indirect,         // indirect light: the sky's, the ray-traced probe grid
    Reflections,      // the sky's, screen space, ray traced
    Water,            // the pool's water: Water::Low, Medium, High
    WaterReflections, // the scene mirrored in the water (Medium and High): off, on
    WaterRefraction,  // the pool's floor through the water (Medium and High): from the frame's image, ray traced
    Caustics,         // the waves' light on the pool's floor (Medium and High): off, on
    Clouds,           // a flat layer, volumetric (32 steps), volumetric (80 steps)
    Rain,             // Rain::Low, Medium, High
    Foliage,          // the palms' and trees' detail by their size on the screen (Vegetation; Foliage below)
    Count,
};
inline constexpr std::size_t kOptionCount = std::size_t(Option::Count);

struct OptionInfo {
    const char* key;  // in --graphics and the scenario command `graphics`
    const char* name; // in the menu
    std::array<const char*, 4> keys;
    std::array<const char*, 4> names;
    std::uint8_t count; // choices
};
const std::array<OptionInfo, kOptionCount>& graphicsOptions();

// How far the palms, trees and shrubs keep their whole meshes: they change to lighter ones (fewer, larger leaves,
// coarser leaflets and wood) as their leaves shrink on the screen. Full: the whole meshes at any distance.
enum class Foliage : std::uint8_t { Low, Medium, High, Full };
// A leaf's length on the screen (render pixels) down to which a plant keeps its whole mesh, and its first lighter
// one; under the second it takes its lightest. Full: none.
struct FoliageDistances {
    float whole, reduced;
};
FoliageDistances foliageDistances(Foliage foliage);

struct Graphics {
    float renderScale = 1.0f; // 0.25..1 of the window's pixels
    std::array<std::uint8_t, kOptionCount> choice{};

    std::uint8_t operator[](Option option) const { return choice[std::size_t(option)]; }
    std::uint8_t& operator[](Option option) { return choice[std::size_t(option)]; }
    Foliage foliage() const { return Foliage((*this)[Option::Foliage]); }
    // A quality level's choices: all but the resolution (render scale and upscaling) kept.
    Graphics with(Quality quality) const;
    // The quality level whose choices these are (the resolution aside), if any.
    std::optional<Quality> quality() const;
    friend bool operator==(const Graphics&, const Graphics&) = default;
};

// The graphics of a quality level at a render scale (0.25..1). Ultra traces shadows of the sky, reflections and
// indirect light where the device can (screen-space ones elsewhere); Low draws the clouds as a flat layer.
Graphics preset(Quality quality, float renderScale);
quench::render::RenderSettings renderSettings(const Graphics& graphics);
// One option by its keys ("occlusion", "traced"); an error names what it could not read.
quench::Result<void> setOption(Graphics& graphics, std::string_view key, std::string_view value);
// Every option as "key=value" pairs joined by commas, as --graphics reads them (the render scale is its own option).
std::string describe(const Graphics& graphics);
// Whether the device can run a choice (the ray-traced ones, MetalFX's upscalers); a choice it cannot falls back.
bool available(Option option, std::uint8_t choice, const quench::gpu::Caps& caps);

struct WeatherPreset {
    const char* name; // in the menu
    const char* key;  // in scenarios
    quench::weather::Settings settings;
    float shower = 0.0f; // precipitation of a cell standing over the court (0: none)
    quench::weather::CloudType showerType = quench::weather::CloudType::Stratus;
    float poolWind = 0.0f; // the wind over the pool (m/s): the weather's; the court's low walls do not stop it
    float haze = 0.0f;     // fog density over the paving (1/m): the rain's spray and mist
    // What a closed deck of this weather passes of the light above it (the renderer's estimate: a third under thin
    // stratus, a tenth under a storm): the camera opens up by it, as a photographer would.
    float deck = 0.3f;
    // RenderSettings::cloudAdaptation by day: how far the exposure follows the light under the clouds of the moment.
    float adaptation = 0.35f;
};
const std::array<WeatherPreset, 6>& weatherPresets();

struct TimePreset {
    const char* name;
    const char* key;
    float elevation; // the sun's (degrees); at night the moon's
    float azimuth;   // degrees from -z toward +x
    bool night;
    float brightness = 1.0f; // the exposure's share kept: a dusk and a night stay darker than the day
};
const std::array<TimePreset, 4>& timePresets();

template <class Presets>
std::optional<std::size_t> findPreset(const Presets& presets, std::string_view key) {
    for (std::size_t i = 0; i < presets.size(); ++i)
        if (key == presets[i].key) return i;
    return std::nullopt;
}

// What the game starts with: the menu's choices as command-line options (--quality, --render-scale, --graphics,
// --weather, --time, --shot, --menu), so that starting again on another GPU backend keeps them.
struct StartOptions {
    std::optional<Quality> quality;   // without one: by the device
    std::optional<float> renderScale; // 0.25..1; without one: by the device
    // "key=value" pairs (describe) that change the quality level's choices one by one, applied after it.
    std::vector<std::pair<std::string, std::string>> graphics;
    std::size_t weather = 0; // weatherPresets()
    std::size_t time = 2;    // timePresets()
    std::size_t shot = 0;    // the viewpoint, from 0
    bool menu = false;       // the menu open
    bool help = false;       // --help was among the arguments
};
inline constexpr std::size_t kShotCount = 8;
// Reads them from the game's arguments; an error names the argument it could not read.
quench::Result<StartOptions> parseStartOptions(std::span<const std::string_view> args);
// The arguments that start the game again on `backend` ("metal" or "sdl") as it stands: `old` (the command line it
// was started with) without its --gpu-backend and its start options, then the backend, `now` and every graphics
// option of `graphics` (its render scale is now.renderScale's).
std::vector<std::string> relaunchArguments(std::span<const std::string> old, std::string_view backend,
                                           const StartOptions& now, const Graphics& graphics);

// The sky, the fog, the exposure and the sun (or the moon) for a time of day under a weather.
struct Lighting {
    quench::render::Environment environment;
    quench::render::LightDesc sun;
};
Lighting lighting(const TimePreset& time, const WeatherPreset& weather);

} // namespace squall
