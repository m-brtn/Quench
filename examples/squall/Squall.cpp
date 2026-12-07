#include "Architecture.h"
#include "Festoon.h"
#include "Furniture.h"
#include "LeafLitter.h"
#include "Vegetation.h"

#include <quench/app/App.h>
#include <quench/app/Input.h>
#include <quench/audio/WeatherAudio.h>
#include <quench/render/Renderer.h>

#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <format>

namespace squall {
namespace {

using namespace quench;

struct Shot {
    glm::vec3 eye;
    glm::vec3 target;
    float fovDegrees;
};

constexpr std::array<Shot, 8> kShots{{
    {{-11.55f, 1.68f, 13.65f}, {0.30f, 2.24f, -9.20f}, 52.0f},
    {{7.85f, 1.57f, 10.4f}, {-1.85f, 2.10f, -13.7f}, 51.0f},
    {{-7.9f, 1.75f, 6.0f}, {9.0f, 8.0f, -12.0f}, 29.0f},
    {{-6.88f, 0.91f, 6.65f}, {-5.70f, -0.13f, 4.80f}, 47.0f},
    {{-11.78f, 1.24f, 9.98f}, {-13.30f, 0.58f, 7.36f}, 46.0f},
    {{-9.25f, 5.68f, 12.40f}, {-12.55f, 6.43f, 8.62f}, 34.0f},
    {{3.95f, 1.70f, 10.55f}, {4.75f, -1.05f, 5.10f}, 49.0f},
    {{-4.55f, 1.78f, -14.90f}, {-2.30f, 3.54f, -17.13f}, 33.0f},
}};

constexpr glm::vec2 kWindDirection{0.94f, 0.34f};

render::RenderSettings stormRendering(bool mobile) {
    render::RenderSettings settings;
    settings.clouds = render::Clouds::Volumetric;
    settings.cloudSteps = mobile ? 32 : 80;
    settings.skyCubeFacesPerFrame = 2;
    settings.rain = mobile ? render::Rain::Medium : render::Rain::High;
    settings.water = mobile ? render::Water::Medium : render::Water::High;
    settings.waterCaustics = false;
    settings.waterWakes = false;
    settings.ambientOcclusion = mobile ? render::AmbientOcclusion::ScreenSpace : render::AmbientOcclusion::RayTraced;
    settings.screenSpaceFallbacks = true;
    settings.occlusionRadius = 2.6f;
    settings.occlusionRays = 3;
    settings.indirectLight = mobile ? render::IndirectLight::Sky : render::IndirectLight::Probes;
    settings.probeSpacing = 2.35f;
    settings.probeCascades = 2;
    settings.probeRelocation = true;
    settings.probeUpdatePeriod = 4;
    settings.reflections = mobile ? render::Reflections::ScreenSpace : render::Reflections::RayTraced;
    settings.reflectionRoughness = 0.49f;
    settings.sharpen = 0.03f;
    settings.toneCurve = render::ToneCurve::Aces;
    settings.vignette = 0.10f;
    settings.bloomStrength = 0.035f;
    settings.renderScale = mobile ? 0.72f : 1.0f;
    return settings;
}

void lightCourt(render::Scene& scene) {
    render::Environment sky;
    // A little dusk light remains along the coast. The overcast takes its irradiance
    // from this dome, while the luminaires keep their own colour and output.
    sky.skyZenith = {0.17f, 0.24f, 0.35f};
    sky.skyHorizon = {0.61f, 0.54f, 0.53f};
    sky.skyGround = {0.036f, 0.046f, 0.055f};
    sky.skyAmbient = {0.61f, 0.72f, 0.90f};
    sky.groundAmbient = {0.036f, 0.038f, 0.044f};
    sky.atmosphere = 0.12f;
    sky.sunGlow = glm::vec3(0.0f);
    sky.sunDisc = glm::vec3(0.0f);
    sky.fogColor = {0.14f, 0.19f, 0.24f};
    sky.fogDensity = 0.021f;
    sky.fogBaseHeight = 2.0f;
    sky.fogFalloff = 0.027f;
    sky.fogSunScatter = 0.18f;
    sky.exposure = 1.23f;
    sky.whiteBalance = {0.97f, 1.02f};
    scene.setEnvironment(sky);
}

weather::Settings stormSettings() {
    weather::Settings storm;
    storm.seed = 9307;
    storm.coverage = 1.0f;
    storm.type = weather::CloudType::Stratus;
    storm.typeVariation = 0.10f;
    storm.precipitation = 0.48f;
    storm.cirrus = 0.0f;
    storm.wind = {.direction = kWindDirection, .speed = 21.0f, .gusts = 0.95f, .turbulence = 0.74f};
    storm.featureSize = 2300.0f;
    storm.cloudBase = 460.0f;
    storm.cloudTop = 2850.0f;
    storm.lightning = 0.0f;
    return storm;
}

water::WaterDesc poolWater() {
    water::WaterDesc pool;
    pool.level = -0.24f;
    pool.halfExtent = {6.05f, 10.05f}; // extend under the coping so the water closes against its face
    pool.sea.windDirection = kWindDirection;
    pool.sea.windSpeed = 13.5f;
    pool.sea.fetch = 18.0f;
    pool.sea.depth = 1.6f;
    pool.sea.amplitude = 0.81f;
    pool.sea.choppiness = 0.94f;
    pool.sea.alignment = 0.32f;
    // Longer residual chop crosses the short ripples raised directly by the wind inside the walls.
    pool.sea.swellHeight = 0.25f;
    pool.sea.swellPeriod = 1.36f;
    pool.sea.swellDirection = {0.64f, 0.77f};
    pool.look.absorption = {0.37f, 0.255f, 0.24f};
    pool.look.scattering = {0.0028f, 0.005f, 0.0052f};
    pool.look.foam = 0.0f;
    return pool;
}

class Squall final : public app::Game {
public:
    Result<void> init(app::App& app) override {
        auto renderer = render::Renderer::create(app.device(), stormRendering(app.mobile()));
        if (!renderer) return Error{renderer.error()};
        m_renderer.emplace(std::move(*renderer));
        m_scene.emplace(app.device());
        lightCourt(*m_scene);
        auto timber = loadFinish(*m_scene, "wood");
        if (!timber) return Error{timber.error()};
        const auto rainfall = m_weather.rainVelocity({0, 10, 0});
        const glm::vec2 rainDriftPerMetre = glm::vec2(rainfall.x, rainfall.z) / -rainfall.y;
        if (auto result = addArchitecture(*m_scene, *m_renderer, *timber, rainDriftPerMetre); !result) return result;
        if (auto result = addFurniture(*m_scene, *m_renderer, *timber); !result) return result;
        if (auto result = m_festoon.create(*m_scene); !result) return result;
        if (auto result = m_vegetation.create(*m_renderer, *m_scene); !result) return result;
        if (auto result = m_litter.create(*m_scene); !result) return result;
        m_scene->setWater(poolWater());
        // The shower has been over the coast long enough to soak the paving before the first frame.
        m_weather.addCell({.radius = 690.0f,
                           .type = weather::CloudType::Stratus,
                           .coverage = 1.0f,
                           .precipitation = 0.92f,
                           .drifts = false});
        m_weather.setTime(180.0);
        m_weatherAudio.emplace(app.audio(), audio::WeatherSoundDesc{.volume = 0.66f});
        selectShot(0);
        auto& input = app.input();
        auto key = [&](std::string_view name) {
            return input.addAction(std::string(name), {*app::Binding::key(name)});
        };
        m_forward = key("W");
        m_back = key("S");
        m_left = key("A");
        m_right = key("D");
        m_next = key("Space");
        m_quit = key("Escape");
        m_shotKeys = {key("1"), key("2"), key("3"), key("4"), key("5"), key("6"), key("7"), key("8")};
        return {};
    }

    void fixedStep(app::App&, double dt) override {
        m_weather.setWetnessFocus({m_eye.x, m_eye.z});
        m_weather.update(dt);
        m_festoon.update(*m_scene, m_weather, float(dt));
        m_vegetation.update(*m_scene, m_weather, float(dt));
        m_litter.update(*m_scene, m_weather, float(dt));
    }

    void update(app::App& app, double dt) override {
        auto& input = app.input();
        if (input.pressed(m_next)) selectShot((m_shot + 1) % kShots.size());
        for (std::size_t i = 0; i < m_shotKeys.size(); ++i)
            if (input.pressed(m_shotKeys[i])) selectShot(i);
        if (input.pressed(m_quit)) app.quit();
        glm::vec2 drag(0.0f);
        if (!input.mouseFromTouch() && input.mouseDown(app::MouseButton::Left)) drag = input.mouseDelta();
        const auto fingers = input.fingers();
        if (fingers.size() == 1 && !fingers.front().pressed) drag = fingers.front().delta;
        m_yaw += drag.x * 0.0035f;
        m_pitch = std::clamp(m_pitch - drag.y * 0.0035f, -1.3f, 1.3f);
        const glm::vec3 forward(std::sin(m_yaw), 0.0f, -std::cos(m_yaw));
        const glm::vec3 right(std::cos(m_yaw), 0.0f, std::sin(m_yaw));
        glm::vec3 move = forward * input.axis(m_back, m_forward) + right * input.axis(m_left, m_right);
        move /= std::max(1.0f, glm::length(move));
        m_eye += move * float(dt) * 2.1f;
        m_eye.x = std::clamp(m_eye.x, -17.0f, 17.0f);
        m_eye.z = std::clamp(m_eye.z, -19.0f, 18.0f);
        m_scene->setWeather(m_weather);
        m_weatherAudio->update({.precipitation = m_weather.precipitation(m_eye),
                                .distanceToRain = 0.0f,
                                .cover = std::max(m_renderer->stats().rainCover, 0.0f),
                                .wind = glm::length(m_weather.windAt(m_eye))},
                               dt);
    }

    void render(app::App&, app::Frame& frame) override {
        const float h = std::cos(m_pitch);
        const glm::vec3 direction(h * std::sin(m_yaw), std::sin(m_pitch), -h * std::cos(m_yaw));
        render::View view;
        view.view = glm::lookAt(m_eye, m_eye + direction, glm::vec3(0, 1, 0));
        view.time = m_weather.time();
        view.fovY = glm::radians(kShots[m_shot].fovDegrees);
        view.probeCenter = glm::vec3(0, 3, 0);
        view.cut = m_cut;
        m_renderer->render(*m_scene, view, frame.commands, frame.target, frame.output);
        m_cut = false;
    }

    std::optional<double> scenarioValue(std::string_view name) const override {
        const auto& stats = m_renderer->stats();
        if (name == "rt_ao") return m_renderer->effects().ambientOcclusion == render::AmbientOcclusion::RayTraced;
        if (name == "rt_reflections") return m_renderer->effects().reflections == render::Reflections::RayTraced;
        if (name == "ray_instances") return stats.rayInstances;
        if (name == "updated_probes") return stats.probes;
        if (name == "shot") return m_shot + 1;
        if (name == "eye_x") return m_eye.x;
        if (name == "rain") return stats.rainAtCamera;
        if (name == "streaks") return stats.rainStreaks;
        if (name == "wetness") return m_weather.wetness({m_eye.x, m_eye.z}).ground;
        if (name == "water_triangles") return stats.waterTriangles;
        if (name == "wave_height") return stats.waterHeight;
        if (name == "reflection_steps") return stats.waterReflectionSteps;
        if (name == "wind") return glm::length(m_weather.windAt({9, 8, -12}));
        if (name == "festoon_sway") return m_festoon.eastDeflection();
        if (name == "water_lights") return stats.waterLights;
        return std::nullopt;
    }

private:
    void selectShot(std::size_t index) {
        m_shot = index;
        m_eye = kShots[index].eye;
        const auto direction = glm::normalize(kShots[index].target - m_eye);
        m_yaw = std::atan2(direction.x, -direction.z);
        m_pitch = std::asin(direction.y);
        m_cut = true;
    }

    std::optional<render::Renderer> m_renderer;
    std::optional<render::Scene> m_scene;
    Vegetation m_vegetation;
    Festoon m_festoon;
    LeafLitter m_litter;
    weather::Weather m_weather{stormSettings()};
    std::optional<audio::WeatherAudio> m_weatherAudio;
    glm::vec3 m_eye{};
    float m_yaw = 0.0f, m_pitch = 0.0f;
    std::size_t m_shot = 0;
    bool m_cut = true;
    app::ActionId m_forward{}, m_back{}, m_left{}, m_right{}, m_next{}, m_quit{};
    std::array<app::ActionId, kShots.size()> m_shotKeys{};
};

} // namespace
} // namespace squall

quench::Result<std::unique_ptr<quench::app::Game>> quench::app::createGame(AppDesc& desc,
                                                                           std::span<const std::string_view> args) {
    desc.name = QUENCH_GAME_NAME;
    desc.version = QUENCH_GAME_VERSION;
    desc.fixedStep = 1.0 / 60.0;
    for (std::string_view arg : args) {
        if (arg != "--help") return Error{std::format("unknown Serein Baths option '{}'", arg)};
        std::puts("Serein Baths: 1-8 or Space to change viewpoint, drag to look, WASD to move, Esc to quit.");
    }
    return std::unique_ptr<Game>(std::make_unique<squall::Squall>());
}
