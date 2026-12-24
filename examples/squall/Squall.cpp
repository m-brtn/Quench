#include "Architecture.h"
#include "BarFit.h"
#include "Court.h"
#include "CourtProps.h"
#include "Festoon.h"
#include "Floats.h"
#include "Furniture.h"
#include "LeafLitter.h"
#include "Settings.h"
#include "TerraceSets.h"
#include "Vegetation.h"

#include <quench/app/App.h>
#include <quench/app/Input.h>
#include <quench/app/Scenario.h>
#include <quench/audio/WeatherAudio.h>
#include <quench/core/Log.h>
#include <quench/core/Parse.h>
#include <quench/gpu/Device.h>
#include <quench/render/Renderer.h>

#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <format>
#include <vector>

namespace squall {
namespace {

using namespace quench;

struct Shot {
    glm::vec3 eye;
    glm::vec3 target;
    float fovDegrees;
};

constexpr std::array<Shot, kShotCount> kShots{{
    {{-11.70f, 1.68f, 10.10f}, {2.20f, 2.10f, -9.20f}, 52.0f},
    {{7.85f, 1.57f, 10.4f}, {-1.85f, 2.10f, -13.7f}, 51.0f},
    {{-7.9f, 1.75f, 6.0f}, {9.0f, 8.0f, -12.0f}, 29.0f},
    {{-6.88f, 0.91f, 6.65f}, {-5.70f, -0.13f, 4.80f}, 47.0f},
    {{-11.78f, 1.24f, 9.98f}, {-13.30f, 0.58f, 7.36f}, 46.0f},
    {{-7.6f, 2.09f, -13.6f}, {0.4f, 1.45f, -21.2f}, 50.0f},
    {{3.95f, 1.70f, 10.55f}, {4.75f, -1.05f, 5.10f}, 49.0f},
    {{-4.55f, 1.78f, -14.90f}, {-2.30f, 3.54f, -17.13f}, 33.0f},
}};

// The eye walks inside the court's outline, this far from its walls (m): clear of the planters along them. It stays
// kEyeClear out of every planter, also of those between the court's levels, so it changes level only on a flight
// of steps, and as far out of the bar behind its counter, the pavilion's screens and the columns of its front.
constexpr float kEyeInset = 1.5f, kEyeClear = 0.3f;
// A walking eye keeps its height over the floor under it; over a step it follows within about a quarter of a second
// (this time constant, s: 95 % of a step in three of them).
constexpr float kEyeSettle = 0.08f;
// A view asked for higher than this over the deck (m) is a view from above: the eye stays where it is put.
constexpr float kAloft = 8.0f;

constexpr glm::vec2 kWindDirection{0.94f, 0.34f};

// Where the eye may stand nearest to a place.
glm::vec2 eyePlace(glm::vec2 place) {
    // Out of a rectangle by its nearest side.
    const auto outOf = [&](glm::vec2 low, glm::vec2 high) {
        low -= kEyeClear, high += kEyeClear;
        if (!(place.x > low.x && place.x < high.x && place.y > low.y && place.y < high.y)) return;
        const float west = place.x - low.x, east = high.x - place.x;
        const float south = place.y - low.y, north = high.y - place.y;
        const float least = std::min({west, east, south, north});
        if (least == west)
            place.x = low.x;
        else if (least == east)
            place.x = high.x;
        else if (least == south)
            place.y = low.y;
        else
            place.y = high.y;
    };
    for (int pass = 0; pass < 2; ++pass) {
        place = court::clampEye(place, kEyeInset);
        for (const court::Planter& planter : court::kPlanters) {
            outOf(planter.low, planter.high);
            if (planter.bastion > 0.0f) {
                const glm::vec2 from = place - planter.bastionCentre;
                const float reach = planter.bastion + kEyeClear, distance = glm::length(from);
                if (distance < reach) {
                    // Out along the radius; from the very middle toward the pool.
                    const glm::vec2 out = distance > 1e-3f ? from / distance : -glm::normalize(planter.bastionCentre);
                    place = planter.bastionCentre + reach * out;
                }
            }
        }
        for (const BarKeepOut& keep : kBarKeepOut) outOf(keep.low, keep.high);
    }
    return place;
}
// Flashes farther than this are not heard: thunder seldom carries farther, and what flashes beyond is silent
// lightning on the horizon.
constexpr float kThunderRadius = 15000.0f;

// How unsteady the wind is over the pool at the weather's strongest gusts: the court's walls, palms and parasols
// break it into eddies.
constexpr float kCourtGustiness = 0.32f;

water::WaterDesc poolWater(float wind, float gusts) {
    water::WaterDesc pool;
    pool.level = -0.24f;
    pool.halfExtent = {6.05f, 10.05f}; // extend under the coping so the water closes against its face
    // A basin: the wind raises its waves over the pool itself (no swell reaches it), from the west wall's lee to the
    // east wall, which sends most of them back; its gusts cross the water as rougher patches.
    pool.sea.windDirection = kWindDirection;
    pool.sea.windSpeed = wind;
    pool.sea.depth = 1.76f;
    pool.sea.choppiness = 0.94f;
    pool.sea.alignment = 0.32f;
    pool.wallReflection = 0.9f; // tiled upright walls under the coping
    // The coping stands 0.24 m over the water. The gusty air that falls over it reaches the water within a few of
    // its heights, so only a narrow strip lies calm.
    pool.lee = 0.5f;
    // The gusts' pressure rocks the whole pool: waves of a metre or two that stand between its walls. And the
    // court's eddies come down on the water as cat's paws: patches of ripples with smooth lanes between them.
    pool.gustiness = kCourtGustiness * gusts;
    // In a storm the pool keeps its chop: waves of a few decimetres cross it and come back from its tiled walls
    // before the film on the water has damped them, and the gusts that fall into the court drive them again, so they
    // stand higher and longer than one run of the wind over 12 m gives them (in a squall about 7 cm and 0.6 m, not
    // 3 cm and 0.25 m). A breeze's ripples die within a few metres of where the wind raised them: none of it then.
    pool.buildUp = 1.0f + 3.0f * glm::smoothstep(6.0f, 18.0f, wind);
    // Its pumps' returns and the eddies over the coping keep ripples of a few decimetres on it in any weather, which
    // lay the net of sunlight on its floor; the wind's chop of a calm day is millimetres long and does not.
    pool.stir = 0.008f;
    // Filtered pool water is about as clear as pure water (which takes about 0.35, 0.06 and 0.015 of red, green and
    // blue light a metre), a little less in blue. Murkier water hides the floor along the few metres a view across the
    // pool runs through it (down and back up), and the pool looks clear only at its edges.
    pool.look.absorption = {0.40f, 0.065f, 0.028f};
    pool.look.scattering = {0.0028f, 0.005f, 0.0052f};
    // No foam: a pool's chop is too small to leave any (its white in a storm is the sky's glint on steep faces).
    pool.look.foam = 0.0f;
    return pool;
}

class Squall final : public app::Game {
public:
    explicit Squall(const StartOptions& start) : m_start(start) {}

    Result<void> init(app::App& app) override {
        m_caps = app.device().caps();
        m_graphics = preset(m_start.quality.value_or(app.mobile() ? Quality::Medium : Quality::Ultra),
                            m_start.renderScale.value_or(app.mobile() ? 0.72f : 1.0f));
        // A window of far more pixels than a 1080p frame (a Retina screen's) starts with MetalFX's temporal
        // upscaling from about as many pixels as a 1080p frame has, where the device has it: about as sharp, and
        // the frame costs what a 1080p one does (at 2812 x 2036 a third of the whole).
        const double pixels = double(app.pixelWidth()) * double(app.pixelHeight());
        if (!m_start.renderScale && !app.mobile() && m_caps.temporalUpscaling && pixels > 1.5 * 1920.0 * 1080.0) {
            m_graphics.renderScale = std::clamp(float(std::sqrt(1920.0 * 1080.0 / pixels)), 0.5f, 1.0f);
            m_graphics[Option::Upscaling] = 2;
        }
        for (const auto& [key, value] : m_start.graphics)
            if (Result<void> set = setOption(m_graphics, key, value); !set) return Error{set.error()};
        auto renderer = render::Renderer::create(app.device(), renderSettings(m_graphics));
        if (!renderer) return Error{renderer.error()};
        m_renderer.emplace(std::move(*renderer));
        m_backend = app.device().caps().backend;
        m_scene.emplace(app.device());
        m_sun = m_scene->addLight({.type = render::LightType::Directional, .color = glm::vec3(0.0f)});
        auto timber = loadFinish(*m_scene, "wood");
        if (!timber) return Error{timber.error()};
        const auto rainfall = m_weather.rainVelocity({0, 10, 0});
        const glm::vec2 rainDriftPerMetre = glm::vec2(rainfall.x, rainfall.z) / -rainfall.y;
        auto stone = loadFinish(*m_scene, "limestone");
        if (!stone) return Error{stone.error()};
        auto lamps = addArchitecture(*m_scene, *m_renderer, *timber, *stone, rainDriftPerMetre);
        if (!lamps) return Error{lamps.error()};
        m_poolLamps = std::move(*lamps);
        if (auto result = addFurniture(*m_scene, *m_renderer, *timber, *stone); !result) return result;
        if (auto result = addBarFit(*m_scene, *m_renderer, *timber, *stone); !result) return result;
        if (auto result = addCourtProps(*m_scene, *m_renderer, *timber, *stone); !result) return result;
        if (auto result = addTerraceSets(*m_scene, *m_renderer, *timber, *stone); !result) return result;
        if (auto result = m_festoon.create(*m_scene); !result) return result;
        if (auto result = m_vegetation.create(*m_renderer, *m_scene); !result) return result;
        if (auto result = m_litter.create(*m_scene); !result) return result;
        // The shower has been over the coast long enough to soak the paving before the first frame.
        applyWeather(m_start.weather);
        if (auto result = m_floats.create(*m_scene, *m_renderer, app.jobs()); !result) return result;
        m_weather.setTime(180.0);
        m_strikesUntil = m_weather.time();
        applyTime(m_start.time);
        m_weatherAudio.emplace(app.audio(), audio::WeatherSoundDesc{.volume = 0.66f});
        selectShot(m_start.shot);
        m_menu = m_start.menu;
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
        m_menuKey = key("Tab");
        m_shotKeys = {key("1"), key("2"), key("3"), key("4"), key("5"), key("6"), key("7"), key("8")};
        return {};
    }

    void fixedStep(app::App&, double dt) override {
        m_weather.setWetnessFocus({m_eye.x, m_eye.z});
        m_weather.update(dt);
        m_festoon.update(*m_scene, m_weather, float(dt));
        m_vegetation.update(*m_scene, m_weather, float(dt));
        m_litter.update(*m_scene, m_weather, float(dt));
        m_floats.update(m_weather, float(dt));
    }

    void update(app::App& app, double dt) override {
        auto& input = app.input();
        if (input.pressed(m_next)) selectShot((m_shot + 1) % kShots.size());
        for (std::size_t i = 0; i < m_shotKeys.size(); ++i)
            if (input.pressed(m_shotKeys[i])) selectShot(i);
        if (input.pressed(m_quit)) app.quit();
        if (input.pressed(m_menuKey)) m_menu = !m_menu;
        m_pixelWidth = app.pixelWidth();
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
        // A view from above stays where it was put until the eye walks; then it comes down into the court.
        if (glm::length(move) > 0.0f) m_aloft = false;
        if (!m_aloft) {
            m_eye += move * float(dt) * 2.1f;
            const glm::vec2 place = eyePlace({m_eye.x, m_eye.z});
            m_eye.x = place.x;
            m_eye.z = place.y;
            // Up and down the steps between the court's levels, as high over the floor as the viewpoint was.
            m_eye.y += (court::floorAt(place) + m_eyeAbove - m_eye.y) * -std::expm1(-float(dt) / kEyeSettle);
        }
        m_vegetation.chooseDetail(*m_scene, m_eye, glm::radians(kShots[m_shot].fovDegrees),
                                  float(app.pixelHeight()) * m_graphics.renderScale, m_graphics.foliage());
        m_floats.draw(*m_scene, float(app.alpha()));
        m_scene->setWeather(m_weather);
        passStrikes();
        m_weatherAudio->update({.precipitation = m_weather.precipitation(m_eye),
                                .distanceToRain = 0.0f,
                                .cover = std::max(m_renderer->stats().rainCover, 0.0f),
                                .wind = glm::length(m_weather.windAt(m_eye))},
                               dt);
    }

    void ui(app::App& app) override {
        const app::WindowRect safe = app.safeArea();
        const float margin = ImGui::GetFontSize() * 0.75f;
        if (m_uiHidden) return;
        ImGui::SetNextWindowPos(ImVec2(float(safe.x) + margin, float(safe.y) + margin), ImGuiCond_Always);
        if (!m_menu) {
            ImGui::SetNextWindowBgAlpha(0.35f);
            ImGui::Begin("##menu button", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
            if (ImGui::Button(app.mobile() ? "Settings" : "Settings (Tab)")) m_menu = true;
            ImGui::End();
            return;
        }
        ImGui::SetNextWindowBgAlpha(0.82f);
        ImGui::Begin("Serein Baths", &m_menu,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoCollapse);
        ImGui::SeparatorText("Graphics");
        const std::optional<Quality> level = m_graphics.quality();
        for (std::size_t i = 0; i < kQualityNames.size(); ++i) {
            if (i > 0) ImGui::SameLine();
            if (ImGui::RadioButton(kQualityNames[i], level == Quality(i))) setQuality(Quality(i));
        }
        if (!level) {
            ImGui::SameLine();
            ImGui::TextDisabled("Custom");
        }
        backendChoice(app);
        int percent = int(std::lround(m_graphics.renderScale * 100.0f));
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
        if (ImGui::SliderInt("Render scale", &percent, 25, 100, "%d%%")) setRenderScale(float(percent) / 100.0f);
        optionChoice(Option::Upscaling);
        const auto& stats = m_renderer->stats();
        ImGui::TextDisabled("%u x %u of %u x %u", stats.renderWidth, stats.renderHeight, app.pixelWidth(),
                            app.pixelHeight());
        if (!app.deterministic()) {
            const app::FrameStats& frame = app.stats();
            if (frame.gpuMs >= 0.0)
                ImGui::TextDisabled("%.0f fps, %.1f ms; GPU %.1f ms", frame.fps, frame.frameMs, frame.gpuMs);
            else
                ImGui::TextDisabled("%.0f fps, %.1f ms", frame.fps, frame.frameMs);
        }
        if (m_openDetails) ImGui::SetNextItemOpen(true);
        m_openDetails = false;
        if (ImGui::TreeNode("Details")) {
            for (std::size_t o = 0; o < kOptionCount; ++o)
                if (Option(o) != Option::Upscaling) optionChoice(Option(o));
            const auto counts = m_vegetation.detailCounts();
            ImGui::TextDisabled("Plants whole %d, lighter %d, lightest %d", counts[0], counts[1], counts[2]);
            ImGui::TreePop();
        }
        ImGui::SeparatorText("Weather");
        const auto& skies = weatherPresets();
        for (std::size_t i = 0; i < skies.size(); ++i) {
            if (i % 3 != 0) ImGui::SameLine();
            if (ImGui::RadioButton(skies[i].name, m_weatherPreset == i)) applyWeather(i);
        }
        ImGui::SeparatorText("Time of day");
        const auto& times = timePresets();
        for (std::size_t i = 0; i < times.size(); ++i) {
            if (i > 0) ImGui::SameLine();
            if (ImGui::RadioButton(times[i].name, m_timePreset == i)) applyTime(i);
        }
        ImGui::Separator();
        ImGui::TextDisabled(app.mobile() ? "Drag to look around."
                                         : "1-8 or Space: viewpoints. Drag: look. WASD: move. Tab: menu. Esc: quit.");
        ImGui::End();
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
        if (name == "shot") return double(m_shot + 1);
        if (name == "eye_x") return m_eye.x;
        if (name == "eye_y") return m_eye.y;
        if (name == "eye_z") return m_eye.z;
        if (name == "eye_floor") return court::floorAt({m_eye.x, m_eye.z});
        if (name == "rain") return stats.rainAtCamera;
        if (name == "streaks") return stats.rainStreaks;
        if (name == "wetness") return m_weather.wetness({m_eye.x, m_eye.z}).ground;
        if (name == "water_triangles") return stats.waterTriangles;
        if (name == "wave_height") return stats.waterHeight;
        if (name == "reflection_steps") return stats.waterReflectionSteps;
        if (name == "water_floor_traced") return stats.waterFloorTraced ? 1.0 : 0.0;
        if (name == "wind") return glm::length(m_weather.windAt({9, 8, -12}));
        if (name == "festoon_sway") return m_festoon.eastDeflection();
        if (name == "water_lights") return stats.waterLights;
        if (name == "lights") return stats.lights;
        if (name == "lamp_images") return stats.lampImages;
        if (name == "menu") return m_menu ? 1.0 : 0.0;
        if (name == "backend_metal") return m_backend == gpu::Backend::Metal ? 1.0 : 0.0;
        if (name == "quality") return m_graphics.quality() ? double(*m_graphics.quality()) : -1.0;
        if (name == "render_scale") return m_graphics.renderScale;
        if (name == "upscaling") return double(m_renderer->effects().upscaling);
        if (name == "foliage_whole") return m_vegetation.detailCounts()[0];
        if (name == "foliage_lighter") return m_vegetation.detailCounts()[1];
        if (name == "foliage_lightest") return m_vegetation.detailCounts()[2];
        if (name == "foliage_triangles") return double(m_vegetation.triangles());
        if (name == "wall_plants") return double(m_vegetation.wallPlants());
        if (name == "wall_plant_triangles") return double(m_vegetation.wallTriangles());
        if (name.starts_with("graphics_")) {
            const auto& options = graphicsOptions();
            for (std::size_t o = 0; o < options.size(); ++o)
                if (name.substr(9) == options[o].key) return m_graphics.choice[o];
            return std::nullopt;
        }
        if (name == "render_share") return m_pixelWidth > 0 ? double(stats.renderWidth) / double(m_pixelWidth) : 0.0;
        if (name == "weather") return double(m_weatherPreset);
        if (name == "time_of_day") return double(m_timePreset);
        if (name == "pool_wind") return m_scene->water() ? m_scene->water()->sea.windSpeed : 0.0;
        if (name == "precipitation") return m_weather.precipitation(m_eye);
        if (name == "cloud_cover") return stats.cloudCover;
        if (name == "exposure") return m_scene->environment().exposure;
        if (name == "sun_light") return glm::length(m_sunColor);
        if (name == "lightning") return m_renderer->settings().lightning ? 1.0 : 0.0;
        if (name == "flashes") return m_flashes;
        if (name == "float_drift") return m_floats.mattressDrift();
        if (name == "can_adrift") return m_floats.canAdrift();
        if (name == "float_flights") return float(m_floats.flights());
        if (name == "floats_afloat") return m_floats.afloat();
        // mattress_x, ring_clear, can_speed, ...: where each is, how high over what it would lie on, how fast.
        constexpr std::array<std::string_view, 3> things{"mattress_", "ring_", "can_"};
        for (std::size_t i = 0; i < things.size(); ++i) {
            if (!name.starts_with(things[i])) continue;
            const std::string_view what = name.substr(things[i].size());
            const glm::vec3 p = m_floats.position(int(i));
            if (what == "x") return p.x;
            if (what == "y") return p.y;
            if (what == "z") return p.z;
            if (what == "clear") return m_floats.clearance(int(i));
            if (what == "speed") return m_floats.speed(int(i));
        }
        if (name == "court_bodies") return m_floats.courtBodies();
        if (name == "eye_in_body") return m_floats.bodiesAt(m_eye);
        if (name == "litter_lowest") return m_litter.lowest();
        if (name == "litter_x") return m_litter.lowestLeaf().x;
        if (name == "litter_y") return m_litter.lowestLeaf().y;
        if (name == "litter_z") return m_litter.lowestLeaf().z;
        return std::nullopt;
    }

    // `quality low|medium|high|ultra`, `render_scale 0.25..1`, `graphics KEY VALUE` (an option of graphicsOptions()),
    // `weather <preset>`, `time_of_day dawn|day|dusk|night`, `menu on|off|details` (details: with its graphics
    // details open), `backend metal|sdl` (starts the game again on the other backend, with the same script; nothing
    // on the backend it runs on): what the menu does.
    app::ScenarioExec scenarioCommand(app::App& app, const app::ScenarioCommand& command) override {
        const std::string_view arg = command.args.empty() ? std::string_view{} : std::string_view(command.args[0]);
        if (command.op == "quality") {
            const auto found = std::find(kQualityKeys.begin(), kQualityKeys.end(), arg);
            if (found == kQualityKeys.end()) return app::ScenarioExec::Failed;
            setQuality(Quality(found - kQualityKeys.begin()));
            return app::ScenarioExec::Done;
        }
        if (command.op == "render_scale") {
            const std::optional<double> value = parseDouble(arg);
            if (!value || *value < 0.25 || *value > 1.0) return app::ScenarioExec::Failed;
            setRenderScale(float(*value));
            return app::ScenarioExec::Done;
        }
        if (command.op == "graphics") {
            if (command.args.size() != 2) return app::ScenarioExec::Failed;
            if (Result<void> set = setOption(m_graphics, command.args[0], command.args[1]); !set) {
                log::error("squall", "graphics: {}", set.error());
                return app::ScenarioExec::Failed;
            }
            applyGraphics();
            return app::ScenarioExec::Done;
        }
        if (command.op == "weather") {
            const auto found = findPreset(weatherPresets(), arg);
            if (!found) return app::ScenarioExec::Failed;
            applyWeather(*found);
            return app::ScenarioExec::Done;
        }
        if (command.op == "time_of_day") {
            const auto found = findPreset(timePresets(), arg);
            if (!found) return app::ScenarioExec::Failed;
            applyTime(*found);
            return app::ScenarioExec::Done;
        }
        if (command.op == "look" || command.op == "fly") {
            // look EX EY EZ TX TY TZ: the eye and a point it looks at (m), a cut. fly: the same without a cut, so
            // that the frame's history (anti-aliasing, the denoisers) carries on: one step of a moving camera.
            if (command.args.size() != 6) return app::ScenarioExec::Failed;
            std::array<float, 6> v{};
            for (std::size_t i = 0; i < v.size(); ++i) {
                const std::optional<double> value = parseDouble(command.args[i]);
                if (!value) return app::ScenarioExec::Failed;
                v[i] = float(*value);
            }
            lookFrom({v[0], v[1], v[2]}, {v[3], v[4], v[5]}, command.op == "look");
            return app::ScenarioExec::Done;
        }
        if (command.op == "menu") {
            // menu on|off|details|hidden: hidden also takes the settings button away (frames for a clip)
            if (arg != "on" && arg != "off" && arg != "details" && arg != "hidden") return app::ScenarioExec::Failed;
            m_menu = arg == "on" || arg == "details";
            m_openDetails = arg == "details";
            m_uiHidden = arg == "hidden";
            return app::ScenarioExec::Done;
        }
        if (command.op == "backend") {
            if (arg != "metal" && arg != "sdl") return app::ScenarioExec::Failed;
            const gpu::Backend backend = arg == "metal" ? gpu::Backend::Metal : gpu::Backend::SdlGpu;
            return switchBackend(app, backend) ? app::ScenarioExec::Done : app::ScenarioExec::Failed;
        }
        return app::ScenarioExec::Unknown;
    }

private:
    // The GPU backend is chosen when the app starts, so the other one starts the game again, with the menu's
    // choices on its command line. Shown where the build has both (Apple platforms).
    void backendChoice(app::App& app) {
        if (!gpu::backendAvailable(gpu::Backend::Metal) || !gpu::backendAvailable(gpu::Backend::SdlGpu)) return;
        ImGui::BeginDisabled(!app.canRelaunch());
        if (ImGui::RadioButton("Metal", m_backend == gpu::Backend::Metal)) switchBackend(app, gpu::Backend::Metal);
        ImGui::SameLine();
        if (ImGui::RadioButton("SDL GPU", m_backend == gpu::Backend::SdlGpu)) switchBackend(app, gpu::Backend::SdlGpu);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (!m_backendError.empty())
            ImGui::TextDisabled("could not restart");
        else if (!app.canRelaunch())
            ImGui::TextDisabled("chosen at launch");
        else
            ImGui::TextDisabled(m_backend == gpu::Backend::Metal ? "ray tracing; switching restarts"
                                                                 : "no ray tracing; switching restarts");
    }

    // Whether the game runs on `backend` or is starting again on it.
    bool switchBackend(app::App& app, gpu::Backend backend) {
        if (backend == m_backend) return true;
        if (!gpu::backendAvailable(backend)) return false;
        const std::vector<std::string> args = relaunchArguments(app.arguments(), gpu::backendName(backend),
                                                                {.quality = m_graphics.quality(),
                                                                 .renderScale = m_graphics.renderScale,
                                                                 .weather = m_weatherPreset,
                                                                 .time = m_timePreset,
                                                                 .shot = m_shot,
                                                                 .menu = m_menu},
                                                                m_graphics);
        if (Result<void> started = app.relaunch(args); !started) {
            log::error("squall", "backend {}: {}", gpu::backendName(backend), started.error());
            m_backendError = started.error();
            return false;
        }
        return true;
    }

    // One option's choices in a row of the menu; those the device cannot run are greyed out.
    void optionChoice(Option option) {
        const OptionInfo& info = graphicsOptions()[std::size_t(option)];
        ImGui::PushID(info.key);
        // One column for every option's choice, past the longest name as it stands in the details' indent.
        float names = 0.0f;
        for (const OptionInfo& other : graphicsOptions()) names = std::max(names, ImGui::CalcTextSize(other.name).x);
        const ImGuiStyle& style = ImGui::GetStyle();
        ImGui::TextUnformatted(info.name);
        ImGui::SameLine(style.WindowPadding.x + style.IndentSpacing + names + 2.0f * style.ItemSpacing.x);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
        if (ImGui::BeginCombo("##choice", info.names[m_graphics[option]])) {
            for (std::uint8_t c = 0; c < info.count; ++c) {
                const bool can = available(option, c, m_caps);
                if (ImGui::Selectable(info.names[c], m_graphics[option] == c,
                                      can ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled) &&
                    m_graphics[option] != c) {
                    m_graphics[option] = c;
                    applyGraphics();
                }
            }
            ImGui::EndCombo();
        }
        if (!available(option, m_graphics[option], m_caps)) {
            ImGui::SameLine();
            ImGui::TextDisabled("not on this device");
        }
        ImGui::PopID();
    }

    void setQuality(Quality quality) {
        m_graphics = m_graphics.with(quality);
        applyGraphics();
    }

    void setRenderScale(float scale) {
        m_graphics.renderScale = std::clamp(scale, 0.25f, 1.0f);
        applyGraphics();
    }

    void applyGraphics() {
        render::RenderSettings settings = renderSettings(m_graphics);
        settings.lightning = weatherPresets()[m_weatherPreset].settings.lightning > 0.0f;
        // lighting() opens the camera for the clouds already. The renderer follows the light that they let through by a
        // little more, less in the dark, where it is the lamps that light the court.
        const TimePreset& time = timePresets()[std::min(m_timePreset, timePresets().size() - 1)];
        settings.cloudAdaptation =
            weatherPresets()[m_weatherPreset].adaptation * (time.night || time.elevation < 0.0f ? 0.5f : 1.0f);
        m_renderer->setSettings(settings);
        m_cut = true;
    }

    // A weather preset: the sky, the shower over the court and the wind over the pool. The ground keeps what the
    // last weather left on it and wets or dries from there.
    void applyWeather(std::size_t index) {
        const WeatherPreset& preset = weatherPresets()[index];
        m_weatherPreset = index;
        m_weather.setSettings(preset.settings);
        if (m_shower != weather::kNoCell) m_weather.removeCell(m_shower);
        m_shower = weather::kNoCell;
        if (preset.shower > 0.0f)
            m_shower = m_weather.addCell({.radius = 690.0f,
                                          .type = preset.showerType,
                                          .coverage = 1.0f,
                                          .precipitation = preset.shower,
                                          .drifts = false});
        const water::WaterDesc pool = poolWater(preset.poolWind, preset.settings.wind.gusts);
        m_scene->setWater(pool);
        m_floats.setWater(pool);
        if (m_timePreset < timePresets().size())
            applyTime(m_timePreset);
        else
            applyGraphics();
    }

    void applyTime(std::size_t index) {
        m_timePreset = index;
        const Lighting light = lighting(timePresets()[index], weatherPresets()[m_weatherPreset]);
        m_scene->setEnvironment(light.environment);
        m_scene->setLight(m_sun, light.sun);
        m_sunColor = light.sun.color * light.sun.intensity;
        // The pool's lamps are on from dusk to dawn (the sun under the horizon), as a resort's timer has them.
        // So are the court's lanterns and the candles on the café tables.
        const bool dark = timePresets()[index].night || timePresets()[index].elevation < 0.0f;
        m_poolLamps.light(*m_scene, dark);
        lightCourtLanterns(*m_scene, dark);
        lightTerraceCandles(*m_scene, dark);
        applyGraphics();
    }

    // The flashes since the last frame, within earshot: their thunder follows when its sound arrives.
    void passStrikes() {
        const double now = m_weather.time();
        if (m_renderer->settings().lightning && now > m_strikesUntil && now - m_strikesUntil < 5.0) {
            const glm::vec2 here(m_eye.x, m_eye.z);
            m_weather.strikes(here, kThunderRadius, m_strikesUntil, now, m_strikeList);
            for (const weather::Strike& strike : m_strikeList) {
                ++m_flashes;
                m_weatherAudio->strike(glm::length(strike.position - here), strike.brightness);
            }
        }
        m_strikesUntil = now;
    }

    void selectShot(std::size_t index) {
        m_shot = index;
        lookFrom(kShots[index].eye, kShots[index].target);
    }

    // A viewpoint: the eye where it may stand nearest to `eye`, at that height, looking at `target`. Walking on, it
    // keeps the height it has here over the floor.
    void lookFrom(glm::vec3 eye, glm::vec3 target, bool cut = true) {
        const glm::vec2 place = eyePlace({eye.x, eye.z});
        // Higher than kAloft over the deck (an aerial view in a scenario) the eye stands where it is asked to,
        // over the garden too; no viewpoint is that high.
        m_aloft = eye.y > court::kDeck + kAloft;
        m_eye = m_aloft ? eye : glm::vec3(place.x, eye.y, place.y);
        m_eyeAbove = m_aloft ? kShots[0].eye.y - court::kDeck : eye.y - court::floorAt(place);
        const auto direction = glm::normalize(target - m_eye);
        m_yaw = std::atan2(direction.x, -direction.z);
        m_pitch = std::asin(direction.y);
        m_cut = m_cut || cut;
    }

    std::optional<render::Renderer> m_renderer;
    std::optional<render::Scene> m_scene;
    Vegetation m_vegetation;
    Festoon m_festoon;
    LeafLitter m_litter;
    PoolFloats m_floats;
    PoolLamps m_poolLamps;
    weather::Weather m_weather{weatherPresets()[0].settings};
    std::optional<audio::WeatherAudio> m_weatherAudio;
    render::LightId m_sun{};
    glm::vec3 m_sunColor{0.0f};
    weather::CellId m_shower = weather::kNoCell;
    double m_strikesUntil = 0.0;
    std::vector<weather::Strike> m_strikeList;
    int m_flashes = 0;
    StartOptions m_start;
    gpu::Backend m_backend = gpu::Backend::Default;
    std::string m_backendError;
    gpu::Caps m_caps;
    Graphics m_graphics;
    std::size_t m_weatherPreset = 0;
    std::size_t m_timePreset = 2;
    bool m_menu = false;
    bool m_openDetails = false;
    std::uint32_t m_pixelWidth = 0;
    glm::vec3 m_eye{};
    float m_eyeAbove = 0.0f; // the eye's height over the court's floor under it (m)
    float m_yaw = 0.0f, m_pitch = 0.0f;
    std::size_t m_shot = 0;
    bool m_cut = true;
    bool m_uiHidden = false; // `menu hidden` in a scenario: no settings button either
    bool m_aloft = false;    // a scripted view from above, left where it was put (see lookFrom)
    app::ActionId m_forward{}, m_back{}, m_left{}, m_right{}, m_next{}, m_quit{}, m_menuKey{};
    std::array<app::ActionId, kShots.size()> m_shotKeys{};
};

} // namespace
} // namespace squall

quench::Result<std::unique_ptr<quench::app::Game>> quench::app::createGame(AppDesc& desc,
                                                                           std::span<const std::string_view> args) {
    desc.name = QUENCH_GAME_NAME;
    desc.version = QUENCH_GAME_VERSION;
    desc.fixedStep = 1.0 / 60.0;
    const Result<squall::StartOptions> start = squall::parseStartOptions(args);
    if (!start) return Error{start.error()};
    if (start->help)
        std::puts("Serein Baths: 1-8 or Space to change viewpoint, drag to look, WASD to move, Tab for the settings "
                  "(graphics, the GPU backend, weather, time of day), Esc to quit.\n"
                  "  --quality low|medium|high|ultra   --render-scale 0.25..1   --shot 1..8   --menu\n"
                  "  --graphics KEY=VALUE,...   one option after another over the quality level:\n"
                  "      upscaling=bilinear|spatial|temporal|denoised   shadows=low|medium|high\n"
                  "      occlusion=off|screen|traced   indirect=sky|probes   reflections=sky|screen|traced\n"
                  "      water=low|medium|high   water-reflections=off|on   caustics=off|on\n"
                  "      clouds=low|medium|high   rain=low|medium|high   foliage=low|medium|high|full\n"
                  "  --weather squall|thunderstorm|rain|overcast|fair|clear   --time dawn|day|dusk|night");
    return std::unique_ptr<Game>(std::make_unique<squall::Squall>(*start));
}
