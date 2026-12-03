// Game UI: quench_ui (docs/ui.md) over a small scene. A HUD of the comic kind: three meters, a radio line whose
// speaker pops in as a sticker (a face drawn from shapes, turned a little) with a speech bubble, an inventory whose
// items are dragged between slots or carried with the gamepad's focus, tips, buttons, and on a touch screen a stick
// under the left thumb. Everything is drawn behind the demo's own windows, which take the mouse first.

#include "Demo.h"

#include <quench/ui/Ui.h>

#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace demo {
namespace {

using namespace quench;
using namespace quench::render;
using ui::Canvas;
using ui::Color;
using ui::Rect;
using ui::rgb;

constexpr int kColumns = 4, kRows = 3, kSlots = kColumns * kRows;
constexpr std::array<const char*, 4> kLines{
    "Kai, do you copy? Good. Try not to touch anything that glows.",
    "The door ahead is sealed from my side. Give me a minute.",
    "If you say \"be careful\" once more, I will come out and carefully strangle you.",
    "Module secured. Nobody saw a thing. Probably.",
};

struct ItemKind {
    const char* name;
    const char* tip;
    Color color;
    int sides; // of its icon: 0 a disc
};
constexpr std::array<ItemKind, 5> kItems{
    ItemKind{"Plasma cutter", "Plasma cutter\nMelee. A hit vents the suit's heat.", rgb(0xffb23a), 3},
    ItemKind{"Pulse rifle", "Pulse rifle\nRanged. Every shot heats the suit.", rgb(0x1ad9cc), 4},
    ItemKind{"Medkit", "Medkit\nRestores 25 health.", rgb(0x3df07a), 0},
    ItemKind{"EMP chip", "EMP chip\nStuns machines. Fits a weapon's socket.", rgb(0x4d7dff), 6},
    ItemKind{"Scrap", "Scrap\nThe workbench rerolls one affix for it.", rgb(0xb8bec9), 5},
};

class HudSection final : public Section {
public:
    HudSection() {
        camera.target = glm::vec3(0.0f, 0.8f, 0.0f);
        camera.distance = 11.0f;
        camera.yaw = glm::radians(30.0f);
        camera.pitch = glm::radians(24.0f);
        m_font = ui::addFont("demo-hud", {"fonts/Manrope-Bold.ttf", "fonts/Manrope-Bold-Cyrillic.ttf"});
        m_ui.theme().font = m_font;
        resetItems();
    }

    std::string_view id() const override { return "hud"; }
    std::string_view title() const override { return "Game UI"; }
    std::string_view about() const override {
        return "A game's interface from quench_ui: meters, a radio line with a sticker face and a speech bubble, an "
               "inventory (drag an item to another slot, or move a focus with the D-pad or the arrows and carry an "
               "item "
               "with A or Return), tips, buttons. Hide the demo's windows (H) to see all of it.";
    }

    Result<void> init(Context& c) override {
        m_scene.emplace(c.app.device());
        Scene& s = *m_scene;
        const Result<MeshId> ground = addMesh(s, planeMesh(glm::vec2(30.0f), 30.0f));
        const Result<MeshId> box = addMesh(s, boxMesh(glm::vec3(0.5f)));
        const Result<MeshId> ball = addMesh(s, sphereMesh(0.5f, 24, 48));
        for (const Result<MeshId>* m : {&ground, &box, &ball})
            if (!*m) return Error{m->error()};
        s.addInstance({.mesh = *ground,
                       .material = addCheckerMaterial(c, s, glm::vec3(0.30f, 0.32f, 0.36f),
                                                      glm::vec3(0.22f, 0.24f, 0.28f), 2.0f)});
        const MaterialId orange = s.addMaterial({.baseColor = glm::vec4(0.9f, 0.4f, 0.1f, 1.0f), .roughness = 0.5f});
        const MaterialId dark = s.addMaterial({.baseColor = glm::vec4(0.12f, 0.13f, 0.16f, 1.0f), .roughness = 0.6f});
        s.addInstance({.mesh = *box, .material = dark, .transform = placed({0.0f, 0.55f, 0.0f}, {0.8f, 1.1f, 0.5f})});
        s.addInstance({.mesh = *box, .material = orange, .transform = placed({0.0f, 1.2f, 0.0f}, {1.1f, 0.2f, 0.55f})});
        m_orb = s.addInstance(
            {.mesh = *ball,
             .material = s.addMaterial({.baseColor = glm::vec4(0.1f, 0.85f, 0.8f, 1.0f), .roughness = 0.3f}),
             .transform = placed({2.5f, 0.5f, 1.0f})});
        m_sun = s.addLight({.type = LightType::Directional});
        setDaylight(s, m_sun, 30.0f, 60.0f);
        return {};
    }

    void update(Context& c, double frameDt) override {
        (void)c;
        m_dt = float(frameDt);
        m_time += frameDt;
        m_scene->setTransform(m_orb, placed({2.5f, 0.5f + 0.25f * float(std::sin(m_time * 2.0)), 1.0f}));
        // The meters live a little: heat climbs and vents, the shield comes back.
        m_heat = 0.5f + 0.5f * float(std::sin(m_time * 1.3));
        m_shield = std::min(1.0f, m_shield + m_dt * 0.25f);
        m_lineAge += m_dt;
    }

    void controls(Context& c) override {
        (void)c;
        if (ImGui::Button("Next line")) nextLine();
        ImGui::SameLine();
        if (ImGui::Button("Hurt")) hurt();
        ImGui::Checkbox("Focus (D-pad, arrows, A / Return)", &m_navigation);
        ImGui::Checkbox("Touch stick", &m_touch);
        if (ImGui::Button("Reset the items")) resetItems();
    }

    void stats(Context& c) override {
        (void)c;
        ImGui::TextWrapped("%d button presses, %d items moved; line %d of %d", m_presses, m_moves, m_line + 1,
                           int(kLines.size()));
        ImGui::TextWrapped("Stick %.2f, %.2f", double(m_stick.x), double(m_stick.y));
    }

    // The interface itself, behind the demo's windows.
    void overlay(Context& c) override {
        const glm::vec2 window = windowSize(c);
        const app::WindowRect area = c.app.safeArea();
        const Rect safe{{float(area.x), float(area.y)}, {float(area.x + area.width), float(area.y + area.height)}};
        Canvas canvas(ImGui::GetBackgroundDrawList(), window, safe, std::max(window.y / 720.0f, 0.6f));
        // The focus is the interface's unless the demo's windows have the keys and the gamepad.
        m_ui.setNavigation(m_navigation && c.sceneInput);
        m_ui.begin(c.app, canvas, m_dt);
        const float u = canvas.unit();
        const ui::TextStyle label{.font = m_font,
                                  .size = 15.0f * u,
                                  .color = rgb(0xffffff),
                                  .outline = 1.5f * u,
                                  .outlineColor = rgb(0x0b0d12)};

        // ---- the meters, bottom left
        struct Meter {
            const char* name;
            float fill;
            Color color;
        };
        const Meter meters[3] = {{"Health", m_health, rgb(0xff4d5e)},
                                 {"Shield", m_shield, rgb(0x1ad9cc)},
                                 {"Heat", m_heat, m_heat > 0.85f ? rgb(0xff5a3c) : rgb(0xffb23a)}};
        float y = safe.max.y - 26.0f * u * 3.0f - 70.0f * u;
        for (const Meter& meter : meters) {
            canvas.text({safe.min.x + 22.0f * u, y - 2.0f * u}, label, meter.name);
            canvas.bar(Rect::at({safe.min.x + 96.0f * u, y}, {210.0f * u, 14.0f * u}), meter.fill, meter.color);
            y += 26.0f * u;
        }

        // ---- the radio line, top middle: the speaker's sticker pops in, the bubble follows
        const float shown = m_ui.presence("line", m_lineAge < 6.0f, 0.3f);
        if (shown > 0.0f) {
            const float pop = ui::easeOutBack(shown);
            const glm::vec2 face(safe.min.x + (safe.size().x * 0.5f) - 250.0f * u, safe.min.y + 96.0f * u);
            {
                const Canvas::Scope turned = canvas.transform(face, glm::radians(-7.0f), pop, shown);
                drawFace(canvas, face, 62.0f * u);
            }
            const Rect body = Rect::at({face.x + 78.0f * u, face.y - 46.0f * u}, {430.0f * u, 92.0f * u});
            {
                const Canvas::Scope grown = canvas.transform(body.min + glm::vec2(0.0f, body.size().y * 0.5f), 0.0f,
                                                             ui::easeOutCubic(shown), shown);
                canvas.bubble(body, face + glm::vec2(52.0f * u, 15.0f * u), rgb(0xfbfbf6), rgb(0x0b0d12), 16.0f * u,
                              3.0f * u);
                canvas.halftone({{body.max.x - 150.0f * u, body.min.y + 4.0f * u}, body.max - glm::vec2(6.0f * u)},
                                rgb(0x1ad9cc, 0.35f), 9.0f * u, 0.0f, 0.8f);
                canvas.text(body.min + glm::vec2(18.0f * u, 14.0f * u),
                            {.font = m_font, .size = 17.0f * u, .color = rgb(0x0b0d12)}, kLines[std::size_t(m_line)],
                            {0.0f, 0.0f}, body.size().x - 36.0f * u);
                // A tag turned against the bubble's edge.
                const glm::vec2 tag(body.max.x - 40.0f * u, body.min.y);
                const Canvas::Scope tilted = canvas.transform(tag, glm::radians(6.0f));
                canvas.rect(Rect::around(tag, {74.0f * u, 24.0f * u}).grown(2.5f * u), rgb(0x0b0d12), 7.0f * u);
                canvas.rect(Rect::around(tag, {74.0f * u, 24.0f * u}), rgb(0xff5a3c), 5.0f * u);
                canvas.text(tag, {.font = m_font, .size = 13.0f * u, .color = rgb(0xffffff)}, "RADIO", {0.5f, 0.5f});
            }
        }

        // ---- the inventory, right
        const float cell = 62.0f * u, gap = 10.0f * u;
        const glm::vec2 gridSize(float(kColumns) * cell + float(kColumns - 1) * gap,
                                 float(kRows) * cell + float(kRows - 1) * gap);
        const glm::vec2 grid(safe.max.x - gridSize.x - 34.0f * u, safe.min.y + (safe.size().y - gridSize.y) * 0.5f);
        m_ui.panel({grid - glm::vec2(16.0f * u, 44.0f * u), grid + gridSize + glm::vec2(16.0f * u, 62.0f * u)});
        canvas.text(grid - glm::vec2(0.0f, 34.0f * u), {.font = m_font, .size = 18.0f * u, .color = rgb(0xf2f4f8)},
                    "Inventory");
        for (int i = 0; i < kSlots; ++i) {
            const Rect slot =
                Rect::at(grid + glm::vec2(float(i % kColumns), float(i / kColumns)) * (cell + gap), glm::vec2(cell));
            const int item = m_slots[std::size_t(i)];
            const ui::SlotEvent event = m_ui.slot(i, slot, item >= 0);
            if (item >= 0) m_ui.tip(kItems[std::size_t(item)].tip);
            if (event.droppedFrom >= 0) {
                std::swap(m_slots[std::size_t(i)], m_slots[std::size_t(event.droppedFrom)]);
                ++m_moves;
            }
            if (item >= 0 && !event.dragging) drawItem(canvas, slot.center(), cell * 0.3f, item);
        }
        // ---- buttons under it
        const float buttonY = grid.y + gridSize.y + 16.0f * u;
        const float buttonW = (gridSize.x - gap) * 0.5f;
        if (m_ui.button("next", Rect::at({grid.x, buttonY}, {buttonW, 34.0f * u}), "Next line").pressed) nextLine();
        m_ui.tip("The speaker says the next line.");
        if (m_ui.button("hurt", Rect::at({grid.x + buttonW + gap, buttonY}, {buttonW, 34.0f * u}), "Hurt").pressed)
            hurt();
        m_ui.tip("The shield takes the damage first.");
        // The item in the air, over the slots.
        if (m_ui.dragged() >= 0 && m_slots[std::size_t(m_ui.dragged())] >= 0) {
            const Canvas::Scope lifted = canvas.transform(m_ui.dragPoint(), glm::radians(-8.0f), 1.2f);
            drawItem(canvas, m_ui.dragPoint(), cell * 0.3f, m_slots[std::size_t(m_ui.dragged())]);
        }

        // ---- a stick for the left thumb
        m_stick = glm::vec2(0.0f);
        if (m_touch)
            m_stick = m_ui.stick("move",
                                 {{safe.min.x, safe.min.y + safe.size().y * 0.35f},
                                  {safe.min.x + safe.size().x * 0.4f, safe.max.y - 150.0f * u}},
                                 54.0f * u);
        m_tip = m_ui.tipShown();
        m_ui.end();
    }

    Scene& scene() override { return *m_scene; }

    // A press or a drag on the interface is not the camera's; the D-pad is the interface's while its focus is on.
    bool pointerOnInterface() const override { return m_ui.pointerOverUi(); }
    bool ownsDpad() const override { return m_navigation; }

    std::optional<double> value(std::string_view name) const override {
        if (name == "ui_presses") return double(m_presses);
        if (name == "ui_moves") return double(m_moves);
        if (name == "ui_line") return double(m_line);
        if (name == "ui_tip") return m_tip ? 1.0 : 0.0;
        if (name == "ui_dragged") return double(m_ui.dragged());
        if (name == "ui_health") return double(m_health);
        if (name == "ui_shield") return double(m_shield);
        if (name == "ui_stick_x") return double(m_stick.x);
        if (name == "ui_stick_y") return double(m_stick.y);
        if (name == "ui_over") return m_ui.pointerOverUi() ? 1.0 : 0.0;
        if (name.starts_with("ui_slot")) {
            const std::optional<float> index = parseFloat(name.substr(7));
            if (index && *index >= 0.0f && *index < float(kSlots)) return double(m_slots[std::size_t(*index)]);
        }
        return std::nullopt;
    }

    bool set(Context& c, std::string_view name, std::string_view value) override {
        (void)c;
        const std::optional<bool> flag = parseBool(value);
        if (name == "ui_focus" && flag) {
            m_navigation = *flag;
        } else if (name == "ui_touch" && flag) {
            m_touch = *flag;
        } else if (name == "ui_reset" && flag) {
            resetItems();
            m_presses = m_moves = 0;
            m_line = 0;
            m_lineAge = 0.0f;
            m_health = m_shield = 1.0f;
        } else {
            return false;
        }
        return true;
    }

    // `@hud:<widget id>`: the middle of a widget of the last frame (`@hud:next`, `@hud:slot:5`).
    std::optional<glm::vec2> point(const Context& c, std::string_view name) const override {
        (void)c;
        if (!name.starts_with("hud:")) return std::nullopt;
        return m_ui.point(name.substr(4));
    }

    void shutdown(Context& c) override {
        (void)c;
        m_scene.reset();
    }

private:
    void resetItems() {
        m_slots.fill(-1);
        m_slots[0] = 0;
        m_slots[1] = 1;
        m_slots[2] = 2;
        m_slots[5] = 3;
        m_slots[9] = 4;
        m_slots[10] = 4;
    }

    void nextLine() {
        ++m_presses;
        m_line = (m_line + 1) % int(kLines.size());
        m_lineAge = 0.0f;
        // The sticker goes and pops in again.
        m_ui.presence("line", false, 0.0f);
    }

    void hurt() {
        ++m_presses;
        const float taken = std::min(m_shield, 0.4f);
        m_shield -= taken;
        m_health = std::max(0.1f, m_health - (0.4f - taken));
    }

    // An item's icon: a disc or a polygon of its kind's colour with an ink edge and a highlight.
    static void drawItem(Canvas& canvas, glm::vec2 center, float radius, int item) {
        const ItemKind& kind = kItems[std::size_t(item)];
        const float ink = radius * 0.16f;
        if (kind.sides == 0) {
            canvas.circle(center, radius + ink, rgb(0x0b0d12));
            canvas.circle(center, radius, kind.color);
        } else {
            std::vector<glm::vec2> points;
            for (int i = 0; i < kind.sides; ++i) {
                const float a = 6.2831853f * float(i) / float(kind.sides) - 1.5708f;
                points.push_back(center + glm::vec2(std::cos(a), std::sin(a)) * radius * 1.12f);
            }
            canvas.polyline(points, rgb(0x0b0d12), ink * 2.0f, true);
            canvas.polygon(points, kind.color);
        }
        canvas.circle(center + glm::vec2(-radius * 0.3f, -radius * 0.32f), radius * 0.2f, rgb(0xffffff, 0.7f));
    }

    // The speaker: a radio operator's bust cut out as a sticker, drawn from flat shapes with one ink weight: dark
    // hair swept from a parting, a headset with a microphone, teal eyes, a raised brow and a smirk, an orange jacket.
    // Its outlines are smooth lines through a few knots, given in the sticker's own units (its radius from its
    // centre, y down).
    static void drawFace(Canvas& canvas, glm::vec2 c, float r) {
        using Path = std::vector<glm::vec2>;
        using Knots = std::initializer_list<glm::vec2>;
        const Color inkColor = rgb(0x0b0d12), skin = rgb(0xf6c9a4), skinShade = rgb(0xe5a988), skinLine = rgb(0xc27a5c);
        const Color hair = rgb(0x2b3354), hairBack = rgb(0x222947), hairLight = rgb(0x5265a3), teal = rgb(0x1ad9cc),
                    white = rgb(0xffffff);
        const Color shell = rgb(0xdfe4ec), slate = rgb(0x2a2f3a), jacket = rgb(0xff5a3c), jacketShade = rgb(0xdb4429),
                    paper = rgb(0xfbfbf6);
        const float ink = r * 0.055f, fine = ink * 0.7f;
        glm::vec2 origin = c;
        float unit = r;
        const auto at = [&](glm::vec2 p) { return origin + p * unit; };
        // A smooth line through the knots (Catmull-Rom): from the first to the last, or around all of them.
        const auto curve = [&](Knots knots, bool closed = false) {
            const int count = int(knots.size());
            const auto knot = [&](int i) {
                return knots.begin()[closed ? (i + count) % count : std::clamp(i, 0, count - 1)];
            };
            Path points;
            for (int i = 0; i < (closed ? count : count - 1); ++i) {
                const glm::vec2 a = knot(i - 1), b = knot(i), d = knot(i + 1), e = knot(i + 2);
                for (int step = 0; step < 6; ++step) {
                    const float t = float(step) / 6.0f;
                    points.push_back(at(0.5f * (2.0f * b + (d - a) * t + (2.0f * a - 5.0f * b + 4.0f * d - e) * t * t +
                                                (3.0f * b - a - 3.0f * d + e) * t * t * t)));
                }
            }
            if (!closed) points.push_back(at(knot(count - 1)));
            return points;
        };
        const auto corners = [&](Knots knots) {
            Path points;
            for (const glm::vec2 knot : knots) points.push_back(at(knot));
            return points;
        };
        // An ellipse, or its arc between two angles (clockwise on the screen from its right end).
        const auto ellipse = [&](glm::vec2 center, glm::vec2 radii, float from = 0.0f, float to = 6.2831853f) {
            const int steps = 24;
            Path points;
            for (int i = 0; i < (to - from > 6.28f ? steps : steps + 1); ++i) {
                const float a = from + (to - from) * float(i) / float(steps);
                points.push_back(at(center + glm::vec2(std::cos(a), std::sin(a)) * radii));
            }
            return points;
        };
        // Lines that meet in corners (a lock's tip): one outline of several, without a point twice.
        const auto join = [](std::initializer_list<Path> pieces) {
            Path points;
            for (const Path& piece : pieces)
                for (const glm::vec2 p : piece)
                    if (points.empty() || glm::distance(points.back(), p) > 0.01f) points.push_back(p);
            if (points.size() > 1 && glm::distance(points.front(), points.back()) <= 0.01f) points.pop_back();
            return points;
        };
        // A fill wants its outline clockwise on the screen (ImGui's; the other way round it comes out wrong).
        const auto clockwise = [](Path points) {
            float area = 0.0f;
            for (std::size_t i = 0; i < points.size(); ++i) {
                const glm::vec2 a = points[i], b = points[(i + 1) % points.size()];
                area += a.x * b.y - b.x * a.y;
            }
            if (area < 0.0f) std::reverse(points.begin(), points.end());
            return points;
        };
        const auto fill = [&](const Path& points, const Color& color) { canvas.polygon(clockwise(points), color); };
        const auto shape = [&](const Path& points, const Color& color) {
            fill(points, color);
            canvas.polyline(points, inkColor, ink, true);
        };
        const auto disc = [&](glm::vec2 center, float radius, const Color& color) {
            fill(ellipse(center, glm::vec2(radius)), color);
        };

        // The cut: the head with its headset, and the shoulders.
        canvas.sticker(clockwise(curve({{-1.14f, 1.05f},
                                        {-1.07f, 0.86f},
                                        {-0.86f, 0.70f},
                                        {-0.75f, 0.48f},
                                        {-0.83f, 0.20f},
                                        {-0.85f, -0.30f},
                                        {-0.76f, -0.66f},
                                        {-0.47f, -1.02f},
                                        {-0.08f, -1.17f},
                                        {0.47f, -1.02f},
                                        {0.76f, -0.66f},
                                        {0.85f, -0.30f},
                                        {0.83f, 0.20f},
                                        {0.75f, 0.48f},
                                        {0.86f, 0.70f},
                                        {1.07f, 0.86f},
                                        {1.14f, 1.05f}})),
                       r * 0.16f);

        // The jacket, the shirt in its opening, the neck with the chin's shadow, the collar, a patch.
        const Path coat = curve({{-1.12f, 1.05f},
                                 {-1.05f, 0.88f},
                                 {-0.80f, 0.77f},
                                 {-0.36f, 0.70f},
                                 {0.36f, 0.70f},
                                 {0.80f, 0.77f},
                                 {1.05f, 0.88f},
                                 {1.12f, 1.05f}});
        fill(coat, jacket);
        fill(join({curve({{-1.12f, 1.05f}, {-1.05f, 0.88f}, {-0.80f, 0.77f}}), corners({{-0.88f, 1.05f}})}),
             jacketShade);
        canvas.polyline(coat, inkColor, ink, true);
        shape(corners({{-0.24f, 0.70f}, {0.24f, 0.70f}, {0.10f, 1.05f}, {-0.10f, 1.05f}}), slate);
        const Path neck = corners({{-0.155f, 0.40f}, {0.155f, 0.40f}, {0.18f, 0.76f}, {0.0f, 0.88f}, {-0.18f, 0.76f}});
        fill(neck, skin);
        fill(corners({{-0.155f, 0.40f}, {0.155f, 0.40f}, {0.17f, 0.66f}, {0.0f, 0.74f}, {-0.17f, 0.66f}}), skinShade);
        canvas.polyline(neck, inkColor, ink, true);
        for (const float side : {-1.0f, 1.0f}) {
            shape(corners({{side * 0.16f, 0.60f}, {side * 0.46f, 0.74f}, {side * 0.30f, 0.99f}, {side * 0.11f, 0.87f}}),
                  paper);
            canvas.line(at({side * 0.80f, 0.77f}), at({side * 0.88f, 1.05f}), inkColor, fine);
        }
        shape(corners({{0.52f, 0.885f}, {0.71f, 0.885f}, {0.71f, 0.98f}, {0.52f, 0.98f}}), teal);

        // The head is a little smaller than the bust and sits higher: its shapes are in a frame of their own.
        origin = c + glm::vec2(0.0f, -0.07f) * r;
        unit = r * 0.93f;

        // The hair behind the head: a bob whose ends turn in at the jaw.
        shape(join({curve({{-0.74f, 0.12f},
                           {-0.80f, -0.15f},
                           {-0.70f, -0.64f},
                           {-0.40f, -0.94f},
                           {0.0f, -1.02f},
                           {0.40f, -0.94f},
                           {0.70f, -0.64f},
                           {0.80f, -0.15f},
                           {0.75f, 0.30f},
                           {0.57f, 0.56f}}),
                    curve({{0.57f, 0.56f}, {0.50f, 0.34f}, {0.50f, 0.12f}})}),
              hairBack);

        // The face: the shadow along one cheek and the one the fringe casts, a blush.
        const Path head = curve({{0.0f, -0.84f},
                                 {0.36f, -0.76f},
                                 {0.56f, -0.45f},
                                 {0.60f, -0.05f},
                                 {0.54f, 0.26f},
                                 {0.31f, 0.55f},
                                 {0.0f, 0.66f},
                                 {-0.31f, 0.55f},
                                 {-0.54f, 0.26f},
                                 {-0.60f, -0.05f},
                                 {-0.56f, -0.45f},
                                 {-0.36f, -0.76f}},
                                true);
        // The fringe's edge on the forehead, from temple to temple: swept from a parting, a lock's tip on the way.
        const Path edge = join({curve({{-0.60f, -0.17f}, {-0.52f, -0.38f}, {-0.38f, -0.55f}, {-0.22f, -0.66f}}),
                                curve({{-0.22f, -0.66f}, {-0.10f, -0.50f}, {0.04f, -0.40f}, {0.16f, -0.35f}}),
                                curve({{0.25f, -0.52f}, {0.42f, -0.44f}, {0.54f, -0.32f}, {0.60f, -0.17f}})});
        fill(head, skin);
        fill(join({curve({{-0.57f, -0.30f}, {-0.60f, -0.05f}, {-0.54f, 0.26f}, {-0.31f, 0.55f}, {-0.08f, 0.645f}}),
                   curve({{-0.08f, 0.645f}, {-0.30f, 0.47f}, {-0.495f, 0.20f}, {-0.575f, -0.05f}, {-0.57f, -0.30f}})}),
             skinShade);
        Path cast(edge.rbegin(), edge.rend());
        for (glm::vec2& p : cast) p.y += unit * 0.09f;
        fill(join({edge, cast}), skinShade);
        canvas.polyline(head, inkColor, ink, true);
        for (const float side : {-1.0f, 1.0f})
            fill(ellipse({side * 0.37f, 0.27f}, {0.10f, 0.06f}), rgb(0xff7a6a, 0.32f));

        // The eyes under their lids, looking at the bubble.
        for (const float side : {-1.0f, 1.0f}) {
            const glm::vec2 eye(side * 0.28f, 0.04f);
            const auto from = [&](float x, float y) { return eye + glm::vec2(side * x, y); };
            fill(ellipse(eye, {0.17f, 0.14f}), white);
            const glm::vec2 iris = eye + glm::vec2(0.03f, 0.01f);
            disc(iris, 0.105f, inkColor);
            disc(iris, 0.085f, rgb(0x0f8f8c));
            disc(iris + glm::vec2(0.0f, 0.03f), 0.05f, teal);
            disc(iris, 0.045f, inkColor);
            disc(iris + glm::vec2(-0.042f, -0.03f), 0.036f, white);
            // The lid over the eye's top and the lash along it, drawn out past the corner.
            const Path lid =
                curve({from(-0.175f, 0.01f), from(-0.08f, -0.07f), from(0.05f, -0.085f), from(0.16f, -0.05f)});
            Path cover = ellipse(eye, {0.175f, 0.145f}, 3.1415927f, 6.2831853f);
            if (side > 0.0f) std::reverse(cover.begin(), cover.end());
            fill(join({lid, cover}), skinShade);
            canvas.polyline(curve({from(-0.175f, 0.01f), from(-0.08f, -0.07f), from(0.05f, -0.085f),
                                   from(0.16f, -0.05f), from(0.235f, -0.07f)}),
                            inkColor, ink * 1.15f, false);
            canvas.polyline(side > 0.0f ? ellipse(eye, {0.17f, 0.14f}, 0.2f, 1.3f)
                                        : ellipse(eye, {0.17f, 0.14f}, 1.84f, 2.94f),
                            skinLine, fine, false);
        }
        // A nose, the lower lip, a smirk.
        canvas.polyline(curve({{0.05f, 0.17f}, {0.08f, 0.25f}, {0.03f, 0.28f}}), skinLine, fine * 1.2f, false);
        fill(ellipse({0.03f, 0.485f}, {0.09f, 0.035f}), rgb(0xe98674));
        canvas.polyline(curve({{-0.13f, 0.41f}, {-0.02f, 0.455f}, {0.10f, 0.44f}, {0.19f, 0.385f}, {0.23f, 0.33f}}),
                        inkColor, ink, false);

        // The fringe over the forehead with its shine; the brows over it, one raised.
        fill(join({edge, curve({{0.60f, -0.17f},
                                {0.67f, -0.42f},
                                {0.63f, -0.66f},
                                {0.46f, -0.86f},
                                {0.22f, -0.96f},
                                {0.0f, -0.98f},
                                {-0.22f, -0.96f},
                                {-0.46f, -0.86f},
                                {-0.63f, -0.66f},
                                {-0.67f, -0.42f},
                                {-0.60f, -0.17f}})}),
             hair);
        canvas.polyline(edge, inkColor, ink, false);
        canvas.polyline(curve({{-0.06f, -0.78f}, {0.16f, -0.72f}, {0.36f, -0.62f}, {0.50f, -0.48f}}), hairLight,
                        unit * 0.06f, false);
        canvas.polyline(curve({{-0.34f, -0.76f}, {-0.46f, -0.64f}, {-0.53f, -0.50f}}), hairLight, unit * 0.05f, false);
        fill(join({curve({{-0.49f, -0.175f}, {-0.31f, -0.255f}, {-0.11f, -0.225f}}),
                   curve({{-0.11f, -0.16f}, {-0.31f, -0.195f}, {-0.48f, -0.145f}})}),
             inkColor);
        fill(join({curve({{0.10f, -0.26f}, {0.29f, -0.35f}, {0.48f, -0.285f}}),
                   curve({{0.47f, -0.255f}, {0.29f, -0.29f}, {0.10f, -0.195f}})}),
             inkColor);

        // The headset: a band over the hair, the ear cups on their cushions, a microphone with a teal light.
        const Path band = curve({{-0.77f, -0.10f},
                                 {-0.74f, -0.52f},
                                 {-0.48f, -0.88f},
                                 {0.0f, -1.01f},
                                 {0.48f, -0.88f},
                                 {0.74f, -0.52f},
                                 {0.77f, -0.10f}});
        canvas.polyline(band, inkColor, unit * 0.085f + ink * 2.0f, false);
        canvas.polyline(band, shell, unit * 0.085f, false);
        // A lock that will not stay under the band.
        const Path lock = join({curve({{-0.25f, -0.91f}, {-0.25f, -1.03f}, {-0.17f, -1.12f}, {-0.04f, -1.16f}}),
                                curve({{-0.04f, -1.16f}, {-0.11f, -1.09f}, {-0.13f, -1.00f}, {-0.11f, -0.91f}})});
        fill(lock, hair);
        canvas.polyline(lock, inkColor, ink, false);
        for (const float side : {-1.0f, 1.0f}) {
            shape(curve({{side * 0.60f, -0.10f}, {side * 0.70f, -0.14f}, {side * 0.70f, 0.20f}, {side * 0.60f, 0.16f}},
                        true),
                  slate);
            shape(curve({{side * 0.70f, -0.17f},
                         {side * 0.86f, -0.14f},
                         {side * 0.88f, 0.03f},
                         {side * 0.86f, 0.20f},
                         {side * 0.70f, 0.23f},
                         {side * 0.67f, 0.03f}},
                        true),
                  shell);
        }
        disc({0.78f, 0.03f}, 0.065f, inkColor);
        disc({0.78f, 0.03f}, 0.04f, teal);
        canvas.polyline(curve({{-0.79f, 0.20f}, {-0.76f, 0.42f}, {-0.60f, 0.56f}, {-0.38f, 0.54f}}), inkColor,
                        ink * 1.2f, false);
        disc({-0.34f, 0.53f}, 0.105f, inkColor);
        disc({-0.34f, 0.53f}, 0.07f, teal);
        disc({-0.36f, 0.51f}, 0.025f, rgb(0xffffff, 0.8f));
    }

    std::optional<Scene> m_scene;
    InstanceId m_orb;
    LightId m_sun;
    ui::Ui m_ui;
    ui::FontId m_font = 0;
    std::array<int, kSlots> m_slots{};
    double m_time = 0.0;
    float m_dt = 0.0f;
    float m_health = 1.0f, m_shield = 1.0f, m_heat = 0.0f;
    float m_lineAge = 0.0f;
    int m_line = 0, m_presses = 0, m_moves = 0;
    // The focus is on from the start (the D-pad works without a switch); the stick is for touch screens, off until
    // asked for, so that a mouse's drag on the scene stays the camera's.
    bool m_navigation = true, m_touch = false, m_tip = false;
    glm::vec2 m_stick{0.0f};
};

} // namespace

std::unique_ptr<Section> makeHudSection() { return std::make_unique<HudSection>(); }

} // namespace demo
