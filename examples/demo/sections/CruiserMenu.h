#pragma once

#include <quench/app/App.h>
#include <quench/app/Input.h>
#include <quench/core/FileSystem.h>
#include <quench/core/Log.h>
#include <quench/render/Renderer.h>
#include <quench/ui/Canvas.h>

#include <SDL3/SDL_scancode.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <string>

namespace demo {
class CruiserMenu {
    using V = glm::vec2;
    using Rect = quench::ui::Rect;
    using App = quench::app::App;
    using Settings = quench::render::RenderSettings;
    enum Option { Scale, Waves, Shadows, Sky, Mirrors, Count };
    using Profile = std::array<int, Count>;
    static constexpr int sizes[]{4, 3, 3, 3, 2};
    static constexpr float scales[]{0.6f, 0.75f, 0.9f, 1.f};
    static constexpr Profile presets[]{{0, 0, 0, 1, 0}, {2, 1, 1, 2, 1}, {3, 2, 2, 2, 1}};
    static constexpr auto file = "cruiser-graphics-v1.txt";
    Profile quality{};
    quench::ui::FontId font{};
    bool graphics = false;
    bool draggingMouse = false;
    std::optional<std::uint64_t> draggingFinger;
    static constexpr const char* routes[]{"Day", "Dawn", "Storm", "Night"};
    int focus = 0;
    int profile() const {
        for (int i = 0; i < 3; ++i)
            if (quality == presets[i]) return i;
        return 3;
    }
    void save(const App& app) const {
        if (app.scripted()) return;
        std::string data;
        for (int v : quality) data += char('0' + v);
        if (auto r = quench::fs::writeUserText(file, data); !r)
            quench::log::warning("cruiser", "Graphics preferences: {}", r.error());
    }
    struct Layout {
        float u;
        V origin;
        explicit Layout(const App& app) {
            auto a = app.safeArea();
            constexpr float height = 330.f;
            u = std::min({float(a.width) / 370.f, float(a.height) / (height + 12.f), 1.55f});
            origin = {float(a.x) + std::min(32.f * u, (float(a.width) - 350 * u) * 0.5f),
                      float(a.y) + (float(a.height) - height * u) * 0.5f};
        }
        V at(float x, float y) const { return origin + V(x, y) * u; }
        Rect row(int i) const { return Rect::at(at(12, 54 + 44.f * float(i)), {326 * u, 44 * u}); }
    };

public:
    static constexpr int routeCount = int(std::size(routes));
    bool open = false;
    enum Result { Stay, Resume, Next, Restart };
    void init(const App& app) {
        font = quench::ui::addFont("cruiser", {"fonts/Manrope-Bold.ttf"});
        quality = app.mobile() ? Profile{2, 0, 1, 2, 1} : Profile{3, 1, 1, 2, 1};
        if (app.scripted() || !quench::fs::userExists(file)) return;
        auto data = quench::fs::readUserText(file);
        if (!data || data->size() != Count) return;
        Profile p{};
        for (std::size_t i = 0; i < Count; ++i) {
            p[i] = (*data)[i] - '0';
            if (p[i] < 0 || p[i] >= sizes[i]) return;
        }
        quality = p;
    }
    void apply(Settings& s) const {
        s.renderScale = scales[quality[Scale]];
        s.water = quench::render::Water(1 + quality[Waves]);
        s.shadowMapSize = 1024u << quality[Shadows];
        s.clouds = quench::render::Clouds(quality[Sky]);
        s.waterReflections = quality[Mirrors] != 0;
    }
    void show() {
        draggingMouse = false;
        draggingFinger.reset();
        open = true;
        graphics = false;
        focus = 0;
    }
    Result input(const App& app, bool back, int& minute, int& sky, int skyCount) {
        const auto& in = app.input();
        Layout l(app);
        constexpr int rows = 6;
        const int move = int(in.keyPressed(SDL_SCANCODE_DOWN)) - int(in.keyPressed(SDL_SCANCODE_UP));
        focus = (focus + rows + move) % rows;
        int step = int(in.keyPressed(SDL_SCANCODE_RIGHT)) - int(in.keyPressed(SDL_SCANCODE_LEFT));
        bool activate = in.keyPressed(SDL_SCANCODE_RETURN);
        auto scrub = [&](V p) {
            minute = int(std::round(1439.f * std::clamp((p.x - l.at(164, 0).x) / (152 * l.u), 0.f, 1.f)));
        };
        auto select = [&](V p, std::optional<std::uint64_t> finger) {
            if (p.y < l.row(0).min.y && Rect::at(l.origin, {350 * l.u, 54 * l.u}).contains(p)) back = true;
            for (int i = 0; i < rows; ++i)
                if (l.row(i).contains(p)) {
                    focus = i;
                    if (!graphics && i == 2 && p.x >= l.at(152, 0).x) {
                        draggingFinger = finger;
                        draggingMouse = !finger;
                        scrub(p);
                        return;
                    }
                    activate = true;
                    step = p.x < l.at(243, 0).x ? -1 : 1;
                }
        };
        if (!in.mouseFromTouch() && in.mousePressed(quench::app::MouseButton::Left))
            select(in.mousePosition(), std::nullopt);
        if (draggingMouse) {
            if (in.mouseDown(quench::app::MouseButton::Left))
                scrub(in.mousePosition());
            else
                draggingMouse = false;
        }
        for (const auto& f : in.fingers())
            if (draggingFinger == f.id) {
                scrub(f.position);
                if (f.released) draggingFinger.reset();
                break;
            } else if (f.pressed && !draggingFinger) {
                select(f.position, f.id);
                break;
            }
        if (back) {
            if (!graphics) return Resume;
            graphics = false;
            focus = 1;
            return Stay;
        }
        if (!graphics) {
            if (focus == 2) {
                if (activate || step) minute = (minute + 1440 + 15 * (step ? step : 1)) % 1440;
                return Stay;
            }
            if (focus == 3) {
                if (activate || step) sky = (sky + skyCount + (step ? step : 1)) % skyCount;
                return Stay;
            }
            if (!activate) return Stay;
            if (focus == 0) return Resume;
            if (focus == 1) {
                graphics = true;
                focus = 0;
                return Stay;
            }
            return focus == 4 ? Next : Restart;
        }
        if (!activate && !step) return Stay;
        if (!step) step = 1;
        if (focus == 0) {
            int index = profile();
            if (index == 3) index = step > 0 ? -1 : 3;
            quality = presets[(index + 3 + step) % 3];
        } else {
            const auto idx = std::size_t(focus - 1);
            quality[idx] = (quality[idx] + sizes[idx] + step) % sizes[idx];
        }
        save(app);
        return Stay;
    }
    void draw(const App& app, int cruise, float speed, int minute, std::string_view weather) const {
        using namespace quench::ui;
        const Layout l(app);
        auto canvas = Canvas::screen(app);
        const float u = l.u;
        const auto mint = rgb(0x88f4d8), white = rgb(0xf5fbff), muted = rgb(0xabc4cc), ink = rgb(0x092331);
        auto label = [&](float x, float y, float size, Color color, std::string_view text, float align = 0.f) {
            canvas.text(l.at(x, y), {.font = font, .size = u * size, .color = color}, text, {align, 0.5f});
        };
        auto line = [&](float x, float y, float a, float b, Color color) {
            canvas.line(l.at(x, y), l.at(a, b), color, 1.8f * u);
        };
        auto arrow = [&](float x, float y, float d, Color color) {
            line(x - 2 * d, y - 5, x + 3 * d, y, color);
            line(x + 3 * d, y, x - 2 * d, y + 5, color);
        };
        canvas.rect(Rect::at({0, 0}, {float(app.windowWidth()), float(app.windowHeight())}), rgb(0x041623, 0.31f));
        const auto box = Rect::at(l.origin, {350 * u, 330 * u});
        canvas.rect(box, rgb(0x061927, 0.945f), 17 * u);
        canvas.frame(box, rgb(0xffffff, 0.16f), u, 17 * u);
        if (graphics) {
            arrow(28, 28, -1, mint);
            label(48, 28, 21, white, "Graphics");
            label(327, 28, 13, mint, "Back", 1);
        } else {
            for (float y : {25.f, 31.f}) {
                line(22, y, 29, y - 4, mint);
                line(29, y - 4, 36, y, mint);
                line(36, y, 43, y - 4, mint);
            }
            label(55, 28, 19, white, "CRUISER");
            label(326, 28, 13, mint, "PAUSED", 1);
        }
        constexpr const char* main[]{"Resume", "Graphics", "Time of day", "Weather", "Next cruise", "Restart cruise"};
        constexpr const char* names[]{"Preset", "Resolution", "Water", "Shadows", "Clouds", "Reflections"};
        constexpr const char* values[][4] = {{"Performance", "Balanced", "Quality", "Custom"},
                                             {"60 %", "75 %", "90 %", "100 %"},
                                             {"Low", "Medium", "High"},
                                             {"1024", "2048", "4096"},
                                             {"Off", "Layer", "Volumetric"},
                                             {"Off", "On"}};
        for (int i = 0; i < 6; ++i) {
            const auto r = l.row(i);
            const float y = 76 + float(i) * 44;
            const bool primary = !graphics && i == 0;
            const bool hover = !app.mobile() && r.contains(app.input().mousePosition());
            canvas.rect(r.grown(-1.5f * u),
                        primary ? mint
                                : rgb(0xbdeeff, hover        ? 0.2f
                                                : i == focus ? 0.14f
                                                             : 0.045f),
                        9 * u);
            label(27, y, 15, primary ? ink : white, graphics ? names[i] : main[i]);
            if (graphics) {
                const int v = i ? quality[std::size_t(i - 1)] : profile();
                label(243, y, 14, mint, values[i][v], 0.5f);
                arrow(177, y, -1, muted);
            }
            if (!graphics && i == 2) {
                label(116, y, 13, mint, std::format("{:02}:{:02}", minute / 60, minute % 60));
                const float knob = 164.f + 152.f * float(minute) / 1439.f;
                line(164, y, 316, y, muted);
                if (knob > 164) line(164, y, knob, y, mint);
                canvas.circle(l.at(knob, y), 6 * u, mint);
                continue;
            }
            if (!graphics && i == 3) {
                label(243, y, 14, mint, weather, 0.5f);
                arrow(177, y, -1, muted);
            }
            if (!graphics && i == 4) label(299, y, 13, muted, routes[(cruise + 1) % routeCount], 1);
            arrow(315, y, 1, primary ? ink : mint);
        }
        if (!graphics) {
            label(26, 322, 11, muted, routes[cruise]);
            label(324, 322, 11, muted, std::to_string(int(std::round(std::abs(speed) * 1.944f))) + " kn", 1);
        }
    }
};
} // namespace demo
