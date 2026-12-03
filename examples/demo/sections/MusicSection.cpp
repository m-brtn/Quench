// Music on demand: three tracks a web build leaves out of the page's first download (quench_add_game's
// DEFERRED_ASSETS; docs/assets.md, "Deferred assets"). Each waits on the server beside the page until the section asks
// for it (fs::requestAsset) and is streamed once it has arrived (AudioSystem::playMusic). Play on a track that is not
// there asks for it and starts it when it is; the next track is asked for a minute before the playing one's
// crossfade and comes in over its last seconds, or at once on Next. Everything the section shows about a file is what
// fs::assetState reports: outside a browser every track is in the app from the start, and nothing is fetched.
//
// The scene: a record deck per track. Dark while its file is on the server, its ring pulsing while the file is on
// its way, lit when it is there, turning with the arm on the record while it plays: clockwise seen from above, as a
// record does, the needle at the record's edge when a track starts and near its label when it ends. The bars behind
// them are the music bus's level over the last seconds.
//
// A streamed file tells the mixer no length and the mixer no position: the section counts the seconds a track has
// played itself and begins the crossfade where the table's length says the track ends.

#include "Demo.h"

#include <quench/audio/AudioSystem.h>
#include <quench/audio/Device.h>
#include <quench/core/FileSystem.h>
#include <quench/core/Log.h>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

namespace demo {
namespace {

using namespace quench;
using namespace quench::render;

struct TrackInfo {
    const char* path;    // through quench::fs
    const char* title;   // as assets/music/CREDITS.md records it
    double length;       // seconds (afinfo's): a streamed file tells the mixer none
    std::uint64_t bytes; // shown while the file is not here: the engine reports no size for a deferred file
    glm::vec3 color;
};

constexpr int kTrackCount = 3;
constexpr std::array<TrackInfo, kTrackCount> kTracks{
    TrackInfo{"music/intro.mp3", "Intro", 177.7, 4371751, {1.0f, 0.52f, 0.10f}},
    TrackInfo{"music/orbital_echoes.mp3", "Forgotten Station", 210.0, 4639012, {0.10f, 0.78f, 0.90f}},
    TrackInfo{"music/post_human_silence.mp3", "Post-Human Silence", 208.4, 4703333, {0.66f, 0.36f, 1.0f}}};

constexpr double kAskAhead = 60.0; // the next track is asked for this long before the playing one's crossfade
constexpr float kFirstFade = 0.5f; // the fade-in of a track that starts in silence
constexpr float kStopFade = 0.5f;  // Stop, and leaving the section
constexpr int kPriorityPlay = 10;  // fs::requestAsset: a track somebody waits for, before the one asked for ahead
constexpr float kPlatter = 1.0f;   // the record's radius
constexpr float kTurn = 2.0f * std::numbers::pi_v<float> * 33.333f / 60.0f; // rad/s
constexpr float kArmRest = 0.10f;   // the arm's angle beside the record (radians)
constexpr float kArmStill = -0.48f; // `set still 1`: the arm of the turning record, most of the way in
constexpr float kArmLength = 1.08f; // from the arm's pivot to its needle
// Where a side begins and ends, from the record's center: inside its edge, outside its label (0.36).
constexpr float kGrooveOuter = 0.93f, kGrooveInner = 0.46f;
constexpr float kStillTurn = 0.6f; // `set still 1`: the turning record
constexpr float kRecordTop = 0.4f; // m above the floor
constexpr int kBars = 32;
constexpr double kBarStep = 0.05;  // s of the level per bar
constexpr float kBarPitch = 0.18f; // m from bar to bar
constexpr float kBarsZ = -3.3f;

// Where each track was when the section was first made in this run: what came with the page's first download, or
// with the app. A reset of the section keeps it.
std::optional<std::array<bool, kTrackCount>> g_atStart;

// The decks stand in a V, the middle one in front: a row of three is as wide as the window, and the demo's windows
// at its left and right would cover the outer two.
glm::vec3 deckCenter(int track) { return {float(track - 1) * 1.7f, 0.0f, track == 1 ? 1.6f : -1.1f}; }

double megabytes(std::uint64_t bytes) { return double(bytes) / 1.0e6; }

std::string clockText(double seconds) {
    const int s = std::max(int(seconds), 0);
    return std::format("{}:{:02}", s / 60, s % 60);
}

class MusicSection final : public Section {
public:
    MusicSection() {
        camera.target = glm::vec3(0.0f, 0.4f, 1.0f);
        camera.distance = 8.6f;
        camera.yaw = glm::radians(6.0f);
        camera.pitch = glm::radians(34.0f);
        camera.maxDistance = 40.0f;
        settings.shadowCascades = 0; // a room without a sun
        settings.bloomStrength = 0.1f;
    }

    std::string_view id() const override { return "music"; }
    std::string_view title() const override { return "Music on demand"; }
    std::string_view about() const override {
        return "Three tracks the web demo leaves out of its first download. Each waits on the server until it is "
               "asked for: Play (or a tap on a deck) fetches the track, then streams it; the next one is asked for a "
               "minute before the end and crosses in over the last seconds, or at once on Next. Outside a browser the "
               "files are inside the app, every track is ready from the start and nothing is fetched: the fetch shows "
               "only in the web demo.";
    }

    Result<void> init(Context& c) override {
        m_scene.emplace(c.app.device());
        Scene& s = *m_scene;
        const Result<MeshId> floor = addMesh(s, planeMesh(glm::vec2(24.0f), 12.0f));
        const Result<MeshId> box = addMesh(s, boxMesh(glm::vec3(0.5f)));
        const Result<MeshId> disk = addMesh(s, diskMesh(1.0f, 64));
        const Result<MeshId> side = addMesh(s, cylinderMesh(1.0f, 0.5f, 64));
        const Result<MeshId> ring = addMesh(s, torusMesh(1.13f, 0.04f, 96, 12));
        for (const Result<MeshId>* m : {&floor, &box, &disk, &side, &ring})
            if (!*m) return Error{m->error()};

        s.addInstance({.mesh = *floor,
                       .material = addCheckerMaterial(c, s, glm::vec3(0.40f, 0.42f, 0.46f),
                                                      glm::vec3(0.29f, 0.31f, 0.35f), 2.0f, 0.5f)});
        // A room at night: black outside, a trace of ambient light and one white lamp over the decks.
        Environment environment;
        environment.skyZenith = environment.skyHorizon = environment.skyGround = glm::vec3(0.003f, 0.004f, 0.006f);
        environment.sunGlow = environment.sunDisc = glm::vec3(0.0f);
        environment.fogColor = glm::vec3(0.003f, 0.004f, 0.006f); // the sky's haze at the horizon
        environment.atmosphere = 0.0f;
        environment.skyAmbient = glm::vec3(0.035f, 0.04f, 0.05f);
        environment.groundAmbient = glm::vec3(0.015f);
        s.setEnvironment(environment);
        s.addLight({.type = LightType::Point,
                    .color = glm::vec3(1.0f, 0.95f, 0.88f),
                    .intensity = 9.0f,
                    .position = glm::vec3(0.0f, 5.5f, 4.5f),
                    .range = 16.0f,
                    .castsShadows = false});

        const MaterialId plinth =
            s.addMaterial({.baseColor = glm::vec4(0.11f, 0.11f, 0.13f, 1.0f), .roughness = 0.45f});
        const MaterialId vinyl =
            s.addMaterial({.baseColor = glm::vec4(0.015f, 0.015f, 0.018f, 1.0f), .roughness = 0.3f});
        const MaterialId steel =
            s.addMaterial({.baseColor = glm::vec4(0.8f, 0.82f, 0.85f, 1.0f), .roughness = 0.3f, .metallic = 1.0f});
        const MaterialId mark = s.addMaterial({.baseColor = glm::vec4(0.85f, 0.85f, 0.8f, 1.0f), .roughness = 0.6f});
        for (int i = 0; i < kTrackCount; ++i) {
            Deck& deck = m_decks[std::size_t(i)];
            const glm::vec3 at = deckCenter(i);
            s.addInstance({.mesh = *box,
                           .material = plinth,
                           .transform = placed(at + glm::vec3(0.0f, 0.15f, 0.0f), glm::vec3(2.5f, 0.3f, 2.5f))});
            // The record: its edge, its top and its label; the mark on it shows the turning.
            s.addInstance(
                {.mesh = *side,
                 .material = vinyl,
                 .transform = placed(at + glm::vec3(0.0f, 0.35f, 0.0f), glm::vec3(kPlatter, 0.1f, kPlatter))});
            s.addInstance(
                {.mesh = *disk,
                 .material = vinyl,
                 .transform = placed(at + glm::vec3(0.0f, kRecordTop, 0.0f), glm::vec3(kPlatter, 1.0f, kPlatter))});
            deck.label = s.addMaterial({.baseColor = glm::vec4(kTracks[std::size_t(i)].color * 0.3f, 1.0f)});
            s.addInstance(
                {.mesh = *disk,
                 .material = deck.label,
                 .transform = placed(at + glm::vec3(0.0f, kRecordTop + 0.005f, 0.0f), glm::vec3(0.36f, 1.0f, 0.36f))});
            deck.ring = s.addMaterial({.baseColor = glm::vec4(0.05f, 0.05f, 0.06f, 1.0f)});
            s.addInstance(
                {.mesh = *ring, .material = deck.ring, .transform = placed(at + glm::vec3(0.0f, 0.33f, 0.0f))});
            deck.mark = s.addInstance({.mesh = *box, .material = mark});
            // The arm on its post at the back right corner.
            s.addInstance(
                {.mesh = *box,
                 .material = steel,
                 .transform = placed(at + kPivot - glm::vec3(0.0f, 0.1f, 0.0f), glm::vec3(0.16f, 0.2f, 0.16f))});
            deck.arm = s.addInstance({.mesh = *box, .material = steel});
            deck.head = s.addInstance({.mesh = *box, .material = plinth});
            deck.lamp = s.addLight({.type = LightType::Point, .intensity = 0.0f, .castsShadows = false});
            deck.state = fs::assetState(kTracks[std::size_t(i)].path);
            deck.bytes = deck.state == fs::AssetState::Present ? fileSize(i) : kTracks[std::size_t(i)].bytes;
        }
        if (!g_atStart) {
            g_atStart.emplace();
            for (int i = 0; i < kTrackCount; ++i)
                (*g_atStart)[std::size_t(i)] = m_decks[std::size_t(i)].state == fs::AssetState::Present;
        }

        // The level's bars on a rail behind the decks.
        s.addInstance(
            {.mesh = *box,
             .material = plinth,
             .transform = placed({0.0f, 0.04f, kBarsZ}, glm::vec3(kBarPitch * float(kBars) + 0.2f, 0.08f, 0.4f))});
        m_barMaterial = s.addMaterial({.baseColor = glm::vec4(0.05f, 0.05f, 0.06f, 1.0f)});
        for (InstanceId& bar : m_barInstances) bar = s.addInstance({.mesh = *box, .material = m_barMaterial});

        m_bus = c.app.audio().findBus("music").value_or(audio::BusId{});
        pose(c, 0.0f);
        return {};
    }

    void enter(Context& c) override {
        (void)c;
        m_active = true;
    }

    void leave(Context& c) override {
        halt(c);
        m_active = false;
    }

    void update(Context& c, double frameDt) override {
        poll();
        advance(c, frameDt);
        pose(c, float(frameDt));
        if (m_still) ++m_stillFrames;
    }

    void controls(Context& c) override {
        const float em = ImGui::GetFontSize();
        ImGui::SeparatorText("Playlist");
        for (int i = 0; i < kTrackCount; ++i) {
            const Deck& deck = m_decks[std::size_t(i)];
            ImGui::PushID(i);
            const bool playing = i == m_playing, waiting = i == m_wanted;
            ImGui::BeginDisabled(!available(i) || playing || waiting);
            if (ImGui::Button(playing   ? "Playing###play"
                              : waiting ? "Waiting###play"
                                        : "Play###play",
                              ImVec2(4.6f * em, 0.0f)))
                play(c, i);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::TextUnformatted(kTracks[std::size_t(i)].title);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%.1f MB, %s", megabytes(deck.bytes), where(i).c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopID();
        }
        if (ImGui::Button("Next")) skip(c);
        ImGui::SameLine();
        if (ImGui::Button("Stop")) halt(c);
        ImGui::SliderFloat("Crossfade (s)", &m_crossfade, 0.5f, 10.0f, "%.1f");
        if (ImGui::SliderFloat("Volume", &m_volume, 0.0f, 1.0f, "%.2f")) applyVolume(c);

        ImGui::SeparatorText("Now");
        if (m_playing >= 0) {
            const TrackInfo& track = kTracks[std::size_t(m_playing)];
            ImGui::TextWrapped("%s", track.title);
            const std::string at = clockText(m_position) + " / " + clockText(track.length);
            ImGui::ProgressBar(float(std::clamp(m_position / track.length, 0.0, 1.0)), ImVec2(-1.0f, 0.0f), at.c_str());
        } else if (m_wanted < 0) {
            ImGui::TextDisabled("Nothing plays.");
        }
        if (m_wanted >= 0)
            ImGui::TextWrapped("Waiting for %s to arrive from the server.", kTracks[std::size_t(m_wanted)].title);
        if (m_fadeFrom >= 0)
            ImGui::ProgressBar(fadeProgress(), ImVec2(-1.0f, 0.0f),
                               std::format("crossfade {:.1f} s", m_fadeLength).c_str());
        ImGui::ProgressBar(std::min(m_level, 1.0f), ImVec2(-1.0f, 0.0f),
                           std::format("music bus {:.2f}", m_level).c_str());
        ImGui::TextWrapped("%s", downloads().c_str());
    }

    void stats(Context& c) override {
        audio::AudioSystem& a = c.app.audio();
        const audio::AudioStats stats = a.stats();
        ImGui::TextWrapped("Streams %u, underruns %llu; %d tracks started, %d crossfades", stats.streams,
                           (unsigned long long)stats.underruns, m_started, m_crossfades);
        if (const audio::Device* device = c.app.audioDevice())
            ImGui::TextWrapped("Output: %s (%s), %u Hz", device->info().name.c_str(), device->info().backend.c_str(),
                               device->info().deviceSampleRate);
        else
            ImGui::TextWrapped("Output: none, offline mix at %u Hz", a.sampleRate());
    }

    // Each deck's title and where its file is: in front of the middle deck, and beside it for the outer two (the
    // left one's text ends at the middle deck, the right one's begins there).
    void overlay(Context& c) override {
        const glm::vec2 window = windowSize(c);
        ImDrawList* draw = ImGui::GetBackgroundDrawList();
        for (int i = 0; i < kTrackCount; ++i) {
            const int side = i - 1;
            const glm::vec3 at = side == 0 ? deckCenter(i) + glm::vec3(0.0f, 0.0f, 1.5f)
                                           : glm::vec3(float(side) * 1.45f, 0.0f, deckCenter(1).z - 0.85f);
            const std::optional<glm::vec2> p = camera.project(at, window);
            if (!p) continue;
            // The pose for a capture shows the titles only: where a file came from differs between platforms.
            const std::string lines[2] = {kTracks[std::size_t(i)].title, m_still ? std::string() : where(i, true)};
            float y = p->y;
            for (const std::string& line : lines) {
                if (line.empty()) continue;
                const ImVec2 size = ImGui::CalcTextSize(line.c_str());
                const float x = p->x - (side < 0 ? size.x : side == 0 ? size.x * 0.5f : 0.0f);
                draw->AddText(ImVec2(std::clamp(x, 4.0f, std::max(window.x - size.x - 4.0f, 4.0f)), y),
                              IM_COL32(240, 240, 240, 255), line.c_str());
                y += size.y;
            }
        }
    }

    // A click or tap on a deck plays its track.
    void click(Context& c, glm::vec2 point) override {
        glm::vec3 origin, direction;
        camera.ray(point, windowSize(c), origin, direction);
        if (direction.y >= -1e-3f) return;
        const glm::vec3 hit = origin + direction * ((kRecordTop - origin.y) / direction.y); // at the records' height
        for (int i = 0; i < kTrackCount; ++i)
            if (glm::distance(glm::vec2(hit.x, hit.z), glm::vec2(deckCenter(i).x, deckCenter(i).z)) < 1.3f) play(c, i);
    }

    Scene& scene() override { return *m_scene; }

    std::optional<double> value(std::string_view name) const override {
        const auto count = [&](auto&& which) {
            int n = 0;
            for (int i = 0; i < kTrackCount; ++i) n += which(i) ? 1 : 0;
            return double(n);
        };
        if (name == "tracks") return double(kTrackCount);
        if (name == "tracks_ready") return count([&](int i) { return present(i); });
        if (name == "tracks_first") return count([&](int i) { return atStart(i); });
        if (name == "tracks_fetched") return count([&](int i) { return present(i) && !atStart(i); });
        if (name == "tracks_failed") return count([&](int i) { return !available(i); });
        if (name == "fetched_bytes") return double(fetchedBytes());
        if (name == "playing") return double(m_playing);
        if (name == "wanted") return double(m_wanted);
        if (name == "started") return double(m_started);
        if (name == "crossfades") return double(m_crossfades);
        if (name == "crossfading") return m_fadeFrom >= 0 ? 1.0 : 0.0;
        if (name == "crossfade") return double(fadeProgress());
        if (name == "crossfade_time") return double(m_crossfade);
        if (name == "position") return m_position;
        if (name == "music_volume") return double(m_volume);
        if (name == "music_level") return double(m_level);
        if (name == "still") return m_still ? 1.0 : 0.0;
        if (name == "still_frames") return double(m_stillFrames);
        // track0_state (fs::AssetState: 0 missing, 1 present, 2 deferred, 3 fetching, 4 failed), track0_asked,
        // track0_turning, track0_bytes, track0_spin (turns a minute, clockwise seen from above), track0_needle (the
        // needle's distance from the record's center, in record radii: over 1 beside the record), ...
        if (name.size() > 7 && name.starts_with("track") && name[5] >= '0' && name[5] < '0' + kTrackCount &&
            name[6] == '_') {
            const int i = name[5] - '0';
            const Deck& deck = m_decks[std::size_t(i)];
            const std::string_view what = name.substr(7);
            if (what == "state") return double(int(deck.state));
            if (what == "asked") return deck.asked ? 1.0 : 0.0;
            if (what == "turning") return deck.turning ? 1.0 : 0.0;
            if (what == "bytes") return double(deck.bytes);
            if (what == "spin") return double(deck.spin);
            if (what == "needle") return double(needleAt(deck.armAngle) / kPlatter);
        }
        return std::nullopt;
    }

    bool set(Context& c, std::string_view name, std::string_view value) override {
        const std::optional<float> number = parseFloat(value);
        const std::optional<bool> flag = parseBool(value);
        const auto track = [&]() -> std::optional<int> {
            if (!number || *number < 0.0f || *number >= float(kTrackCount)) return std::nullopt;
            return int(*number);
        };
        if (name == "fetch" && value == "all") { // asks for every track, plays none
            for (int i = 0; i < kTrackCount; ++i) ask(i, 0);
        } else if (name == "fetch" && track()) {
            ask(*track(), 0);
        } else if (name == "play" && track()) {
            play(c, *track());
        } else if (name == "next" && flag) {
            if (*flag) skip(c);
        } else if (name == "stop" && flag) {
            if (*flag) halt(c);
        } else if (name == "crossfade_time" && number) {
            m_crossfade = std::clamp(*number, 0.1f, 10.0f);
        } else if (name == "music_volume" && number) {
            m_volume = std::clamp(*number, 0.0f, 1.0f);
            applyVolume(c);
        } else if (name == "position" && number && m_playing >= 0) {
            // The section's clock only: the stream plays on from where it is (the mixer has no seek). For checks of
            // what the section does near a track's end without playing three minutes of it.
            m_position = std::clamp(double(*number), 0.0, kTracks[std::size_t(m_playing)].length);
        } else if (name == "still" && flag) {
            // A pose for a capture: the turning record at a fixed angle, the arms where they go, a fixed row of
            // bars in place of the bus's level, titles without the files' states. The camera cut makes the frames
            // from here on independent of how long a download took (the anti-aliasing's jitter counts from a cut):
            // still_frames counts them.
            m_still = *flag;
            m_stillFrames = 0;
            cameraCut = true;
        } else {
            return false;
        }
        poll();
        pose(c, 0.0f);
        return true;
    }

    std::string perfDetails() const override {
        return std::format("tracks_ready={} playing={}", int(*value("tracks_ready")), m_playing);
    }

    void shutdown(Context& c) override {
        if (m_active) halt(c);
        m_scene.reset();
    }

private:
    struct Deck {
        fs::AssetState state = fs::AssetState::Missing;
        bool asked = false;   // the section asked the engine for the file
        bool broken = false;  // it ended as soon as it started: not played again
        bool turning = false; // it plays or fades out
        std::uint64_t bytes = 0;
        double askedAt = -1.0, fetchSeconds = -1.0; // on the section's clock
        float angle = 0.0f;                         // the record's turn
        float armAngle = kArmRest;
        float played = 0.0f; // the share of its track it has played: where its needle is between edge and label
        float spin = 0.0f;   // turns a minute as last posed, clockwise seen from above
        MaterialId label, ring;
        InstanceId mark, arm, head;
        LightId lamp;
        glm::vec3 labelGlow{-1.0f}, ringGlow{-1.0f}, lampLight{-1.0f}; // as last set
    };

    static constexpr glm::vec3 kPivot{1.0f, 0.5f, -1.0f}; // the arm's, from the deck's center

    // The arm's angle with its needle `radius` from the record's center, and the radius at an angle.
    static float armAt(float radius) {
        const float pivot = std::hypot(kPivot.x, kPivot.z);
        const float reach = (radius * radius - pivot * pivot - kArmLength * kArmLength) / (2.0f * kArmLength * pivot);
        return std::asin(std::clamp(reach, -1.0f, 1.0f)) - std::atan2(kPivot.z, kPivot.x);
    }
    static float needleAt(float armAngle) {
        return std::hypot(kPivot.x + kArmLength * std::sin(armAngle), kPivot.z + kArmLength * std::cos(armAngle));
    }

    bool present(int track) const { return m_decks[std::size_t(track)].state == fs::AssetState::Present; }
    bool atStart(int track) const { return g_atStart && (*g_atStart)[std::size_t(track)]; }
    // It can play, now or once it has arrived.
    bool available(int track) const {
        const Deck& deck = m_decks[std::size_t(track)];
        return deck.state != fs::AssetState::Missing && deck.state != fs::AssetState::Failed && !deck.broken;
    }

    std::uint64_t fileSize(int track) const {
        const TrackInfo& info = kTracks[std::size_t(track)];
        if (const Result<std::unique_ptr<fs::Reader>> reader = fs::openAsset(info.path)) return (*reader)->size();
        return info.bytes;
    }

    std::uint64_t fetchedBytes() const {
        std::uint64_t bytes = 0;
        for (int i = 0; i < kTrackCount; ++i)
            if (present(i) && !atStart(i)) bytes += m_decks[std::size_t(i)].bytes;
        return bytes;
    }

    // Where a track's file is, in words (`brief`: for the line under a deck).
    std::string where(int track, bool brief = false) const {
        const Deck& deck = m_decks[std::size_t(track)];
        if (deck.broken) return "cannot be played";
        switch (deck.state) {
        case fs::AssetState::Missing: return "missing";
        case fs::AssetState::Present:
            if (atStart(track)) return brief ? "ready" : "ready (in the app)";
            // No time for a download that took less than the text can tell (a server on the same machine).
            if (deck.fetchSeconds < 0.05) return brief ? "fetched" : "ready (fetched)";
            return brief ? std::format("fetched in {:.1f} s", deck.fetchSeconds)
                         : std::format("ready (fetched in {:.1f} s)", deck.fetchSeconds);
        case fs::AssetState::Deferred: return "on the server";
        case fs::AssetState::Fetching: return "fetching";
        case fs::AssetState::Failed: return brief ? "failed" : "failed (the download did not arrive)";
        }
        return "?";
    }

    // What the first download held and what was fetched since.
    std::string downloads() const {
        int first = 0, fetched = 0, failed = 0;
        std::uint64_t firstBytes = 0, total = 0;
        for (int i = 0; i < kTrackCount; ++i) {
            const Deck& deck = m_decks[std::size_t(i)];
            total += deck.bytes;
            if (atStart(i)) {
                ++first;
                firstBytes += deck.bytes;
            } else if (present(i)) {
                ++fetched;
            } else if (deck.state == fs::AssetState::Failed) {
                ++failed;
            }
        }
        if (first == kTrackCount)
            return std::format("All {} tracks ({:.1f} MB) came with the app: nothing is left to fetch here. The web "
                               "demo keeps them out of its first download.",
                               kTrackCount, megabytes(total));
        std::string text = std::format("First download: {} of {} tracks ({:.1f} of {:.1f} MB of music). Fetched "
                                       "since: {} ({:.1f} MB).",
                                       first, kTrackCount, megabytes(firstBytes), megabytes(total), fetched,
                                       megabytes(fetchedBytes()));
        if (failed > 0) text += std::format(" Failed: {}.", failed);
        return text;
    }

    float fadeProgress() const {
        if (m_fadeFrom < 0) return m_crossfades > 0 ? 1.0f : 0.0f;
        return std::clamp(float(m_fadeTime) / std::max(m_fadeLength, 1e-3f), 0.0f, 1.0f);
    }

    // The next track that can play after `track`, around the list; -1: none (itself, if it is the only one).
    int nextAfter(int track) const {
        for (int k = 1; k <= kTrackCount; ++k) {
            const int next = (track + k + kTrackCount) % kTrackCount;
            if (available(next)) return next;
        }
        return -1;
    }

    // What the engine says about each file.
    void poll() {
        for (int i = 0; i < kTrackCount; ++i) {
            Deck& deck = m_decks[std::size_t(i)];
            const fs::AssetState state = fs::assetState(kTracks[std::size_t(i)].path);
            if (state == deck.state) continue;
            if (state == fs::AssetState::Present) {
                deck.bytes = fileSize(i);
                if (deck.askedAt >= 0.0) deck.fetchSeconds = sectionTime - deck.askedAt;
            }
            deck.state = state;
        }
    }

    // Asks the engine for a track's file (in a browser: its download; elsewhere nothing happens).
    void ask(int track, int priority) {
        Deck& deck = m_decks[std::size_t(track)];
        if (deck.state == fs::AssetState::Deferred) deck.askedAt = sectionTime;
        fs::requestAsset(kTracks[std::size_t(track)].path, priority);
        deck.asked = true;
        deck.state = fs::assetState(kTracks[std::size_t(track)].path);
    }

    // Play: the track starts now if its file is there, else it is asked for and starts when it has arrived (what
    // plays meanwhile plays on).
    void play(Context& c, int track) {
        if (!available(track)) return;
        if (track == m_playing) { // it plays already: nothing else is waited for
            m_wanted = -1;
            return;
        }
        ask(track, kPriorityPlay);
        if (present(track)) {
            m_wanted = -1;
            start(c, track);
        } else {
            m_wanted = track;
        }
    }

    // Next: the track after the playing one (after the one waited for; the first if there is neither).
    void skip(Context& c) {
        const int from = m_wanted >= 0 ? m_wanted : m_playing;
        const int next = nextAfter(from >= 0 ? from : kTrackCount - 1);
        if (next >= 0 && next != from) play(c, next);
    }

    void start(Context& c, int track) {
        audio::AudioSystem& a = c.app.audio();
        // What the new track crosses in from: the playing one if it sounds. One whose stream has not opened yet (Next
        // twice within a frame) never starts, the engine drops it: the new track then crosses in from the track that
        // was to fade out under it, if there is one.
        const audio::SoundState before = m_playing >= 0 ? a.state(m_handle) : audio::SoundState::Ended;
        if (before == audio::SoundState::Playing) {
            m_fadeFrom = m_playing;
            m_fading.push_back(m_handle);
            ++m_crossfades;
        } else if (before == audio::SoundState::Ended) {
            m_fadeFrom = -1;
        }
        const float fade = m_fadeFrom >= 0 ? m_crossfade : kFirstFade;
        if (m_fadeFrom >= 0) {
            m_fadeTime = 0.0;
            m_fadeLength = fade;
        }
        m_handle =
            a.playMusic(kTracks[std::size_t(track)].path, {.crossfade = fade, .volume = m_volume, .loop = false});
        m_playing = track;
        m_position = 0.0;
        ++m_started;
    }

    // Stop, and leaving the section: the music fades out and nothing is waited for. The tracks that fade out under
    // the playing one are stopped by their handles: stopMusic stops the newest track only, so they would fade for
    // the rest of their crossfade, and one whose successor's stream has not opened yet (Next and Stop within a
    // frame) would play on.
    void halt(Context& c) {
        audio::AudioSystem& a = c.app.audio();
        if (m_playing >= 0) a.stopMusic(kStopFade);
        for (const audio::SoundHandle fading : m_fading) a.stop(fading, kStopFade);
        m_fading.clear();
        m_playing = m_wanted = m_fadeFrom = -1;
        m_handle = {};
        m_position = 0.0;
    }

    void applyVolume(Context& c) {
        audio::AudioSystem& a = c.app.audio();
        if (m_playing >= 0) a.setVolume(m_handle, m_volume);
        for (const audio::SoundHandle fading : m_fading) a.setVolume(fading, m_volume);
    }

    // The player, once a frame.
    void advance(Context& c, double dt) {
        audio::AudioSystem& a = c.app.audio();
        if (m_fadeFrom >= 0) {
            m_fadeTime += dt;
            if (m_fadeTime >= double(m_fadeLength)) m_fadeFrom = -1;
        }
        std::erase_if(m_fading, [&a](audio::SoundHandle fading) { return !a.alive(fading); });
        // The track somebody waits for arrived, or will not.
        if (m_wanted >= 0) {
            const int track = m_wanted;
            if (present(track)) {
                m_wanted = -1;
                start(c, track);
            } else if (!available(track)) {
                m_wanted = -1;
            }
        }
        if (m_playing < 0) return;

        const audio::SoundState state = a.state(m_handle);
        if (state == audio::SoundState::Playing) m_position += dt;
        if (state == audio::SoundState::Ended) {
            // It reached its end before the next one came in (the next one's file is not there yet), or it could
            // not be decoded: then it ends as soon as it starts and is left out from now on.
            const int ended = m_playing;
            if (m_position < 1.0) {
                m_decks[std::size_t(ended)].broken = true;
                log::warning("demo", "music: {} ended as it started; left out", kTracks[std::size_t(ended)].path);
            }
            m_playing = -1;
            m_handle = {};
            m_position = 0.0;
            if (m_wanted < 0) {
                const int next = nextAfter(ended);
                if (next >= 0) play(c, next);
            }
            return;
        }
        // The next track: asked for ahead of the crossfade, which ends where the playing track does. While somebody
        // waits for another track, that one comes next instead.
        if (m_wanted >= 0) return;
        const int next = nextAfter(m_playing);
        if (next < 0) return;
        const double fadeAt = kTracks[std::size_t(m_playing)].length - double(m_crossfade);
        if (m_position >= fadeAt - kAskAhead && !m_decks[std::size_t(next)].asked) ask(next, 0);
        if (m_position >= fadeAt && present(next)) start(c, next);
    }

    // The scene: the decks by where their files are and what plays, the bars by the music bus's level.
    void pose(Context& c, float dt) {
        Scene& s = *m_scene;
        audio::AudioSystem& a = c.app.audio();
        const float pulse = m_still ? 0.75f : 0.5f + 0.5f * std::sin(float(sectionTime) * 7.5f);
        const bool sounding = m_playing >= 0 && a.state(m_handle) == audio::SoundState::Playing;
        for (int i = 0; i < kTrackCount; ++i) {
            Deck& deck = m_decks[std::size_t(i)];
            const glm::vec3 at = deckCenter(i);
            const glm::vec3 color = kTracks[std::size_t(i)].color;
            const bool fading = i == m_fadeFrom;
            deck.turning = (i == m_playing && sounding) || fading;
            // 1 while it plays, down to 0 over its fade out.
            const float playing = i == m_playing && sounding ? 1.0f : fading ? 1.0f - fadeProgress() : 0.0f;

            glm::vec3 label(0.0f), ring(0.0f), lamp(0.0f);
            if (deck.broken || deck.state == fs::AssetState::Failed) {
                ring = glm::vec3(1.6f, 0.05f, 0.04f);
                lamp = glm::vec3(0.5f, 0.02f, 0.02f);
            } else if (deck.state == fs::AssetState::Fetching) {
                label = color * (0.05f + 0.35f * pulse);
                ring = color * (0.3f + 3.4f * pulse);
                lamp = color * (0.15f + 0.55f * pulse);
            } else if (deck.state == fs::AssetState::Present) {
                label = color * (0.8f + 2.0f * playing);
                ring = color * (0.5f + 1.9f * playing);
                lamp = color * (0.45f + 0.75f * playing);
            } else if (deck.state == fs::AssetState::Deferred) {
                label = color * 0.015f;
            }
            if (label != deck.labelGlow) {
                deck.labelGlow = label;
                s.setMaterial(deck.label, {.baseColor = glm::vec4(color * 0.3f, 1.0f), .emissive = label});
            }
            if (ring != deck.ringGlow) {
                deck.ringGlow = ring;
                s.setMaterial(deck.ring, {.baseColor = glm::vec4(0.05f, 0.05f, 0.06f, 1.0f), .emissive = ring});
            }
            if (lamp != deck.lampLight) {
                deck.lampLight = lamp;
                s.setLight(deck.lamp, {.type = LightType::Point,
                                       .color = lamp,
                                       .intensity = 4.0f,
                                       .position = at + glm::vec3(0.0f, 1.7f, 1.0f),
                                       .range = 5.0f,
                                       .castsShadows = false});
            }

            // The needle follows the groove from the record's edge to its label over the track; a deck that fades
            // out keeps its needle where the track was left.
            if (i == m_playing) deck.played = float(std::clamp(m_position / kTracks[std::size_t(i)].length, 0.0, 1.0));
            const float armTarget =
                deck.turning ? glm::mix(armAt(kGrooveOuter), armAt(kGrooveInner), deck.played) : kArmRest;
            const float before = deck.angle;
            if (m_still) {
                deck.angle = deck.turning ? kStillTurn : 0.0f;
                deck.armAngle = deck.turning ? kArmStill : kArmRest;
            } else {
                // Clockwise seen from above: the record runs away from the arm's pivot under the needle.
                if (deck.turning) deck.angle = std::fmod(deck.angle - kTurn * dt, 2.0f * std::numbers::pi_v<float>);
                deck.armAngle += (armTarget - deck.armAngle) * (1.0f - std::exp(-6.0f * dt));
            }
            const glm::vec3 out(std::cos(deck.angle), 0.0f, -std::sin(deck.angle));
            if (m_still || !deck.turning) {
                deck.spin = 0.0f;
            } else if (dt > 0.0f) {
                // From the mark's own motion: about the up axis a turn from +x toward -z is counter-clockwise.
                const glm::vec3 was(std::cos(before), 0.0f, -std::sin(before));
                const float turned = std::asin(std::clamp(was.z * out.x - was.x * out.z, -1.0f, 1.0f));
                deck.spin = -turned / dt * 60.0f / (2.0f * std::numbers::pi_v<float>);
            }
            s.setTransform(deck.mark, placed(at + glm::vec3(0.0f, kRecordTop + 0.004f, 0.0f) + 0.66f * out,
                                             glm::vec3(0.5f, 0.006f, 0.05f), deck.angle));
            const glm::vec3 along(std::sin(deck.armAngle), 0.0f, std::cos(deck.armAngle));
            s.setTransform(deck.arm, placed(at + kPivot + 0.5f * along, glm::vec3(0.05f, 0.04f, 1.15f), deck.armAngle));
            s.setTransform(deck.head, placed(at + kPivot + kArmLength * along - glm::vec3(0.0f, 0.045f, 0.0f),
                                             glm::vec3(0.12f, 0.07f, 0.2f), deck.armAngle));
        }

        // The music bus's level (after its volume, with the mixer's falling peak hold), a bar per kBarStep.
        const audio::BusInfo& bus = a.busInfo(m_bus);
        m_level = std::max(bus.peak[0], bus.peak[1]);
        m_barPeak = std::max(m_barPeak, m_level);
        m_barClock += double(dt);
        while (m_barClock >= kBarStep) {
            m_barClock -= kBarStep;
            std::rotate(m_bars.begin(), m_bars.begin() + 1, m_bars.end());
            m_bars.back() = m_barPeak;
            m_barPeak = 0.0f;
        }
        const glm::vec3 barColor = m_playing >= 0 ? kTracks[std::size_t(m_playing)].color : glm::vec3(0.5f);
        if (barColor != m_barColor) {
            m_barColor = barColor;
            s.setMaterial(m_barMaterial, {.baseColor = glm::vec4(barColor * 0.2f, 1.0f), .emissive = barColor * 1.8f});
        }
        for (int b = 0; b < kBars; ++b) {
            const float level = m_still ? 0.1f + 0.8f * std::abs(std::sin(0.45f * float(b) + 0.4f)) *
                                                     (0.35f + 0.65f * float(b) / float(kBars - 1))
                                        : std::sqrt(std::min(m_bars[std::size_t(b)], 1.0f));
            const float height = 0.03f + 2.0f * level;
            s.setTransform(m_barInstances[std::size_t(b)],
                           placed({(float(b) - 0.5f * float(kBars - 1)) * kBarPitch, 0.08f + 0.5f * height, kBarsZ},
                                  glm::vec3(0.12f, height, 0.14f)));
        }
    }

    std::optional<Scene> m_scene;
    std::array<Deck, kTrackCount> m_decks;
    MaterialId m_barMaterial;
    std::array<InstanceId, kBars> m_barInstances;
    std::array<float, kBars> m_bars{}; // the level, oldest first
    glm::vec3 m_barColor{-1.0f};
    float m_barPeak = 0.0f;
    double m_barClock = 0.0;
    audio::BusId m_bus; // the music bus (the master bus if the app has none)
    float m_level = 0.0f;
    bool m_active = false;
    bool m_still = false;
    int m_stillFrames = 0; // frames shown in the pose
    // The player.
    int m_playing = -1; // the track that plays (or starts: its stream is opening)
    int m_wanted = -1;  // the track that starts when its file has arrived
    audio::SoundHandle m_handle;
    double m_position = 0.0; // seconds the playing track has played
    int m_fadeFrom = -1;     // the track that fades out under the playing one
    // Every stream that still fades out (more than one after Next in quick succession), until the engine ends it.
    std::vector<audio::SoundHandle> m_fading;
    double m_fadeTime = 0.0;
    float m_fadeLength = 0.0f;
    float m_crossfade = 3.0f; // seconds
    float m_volume = 0.6f;
    int m_started = 0, m_crossfades = 0;
};

} // namespace

std::unique_ptr<Section> makeMusicSection() { return std::make_unique<MusicSection>(); }

} // namespace demo
