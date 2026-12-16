// A small page per sphere. The base mesh stays visible while a worker builds detail.
// Streaming changes which mesh is available. The renderer then cuts its cluster tree.
#include "Demo.h"

#include <quench/render/MeshStream.h>

#include <imgui.h>

#include <array>
#include <cmath>

namespace demo {
namespace {
using namespace quench;
using namespace quench::render;

constexpr int kColumns = 5, kRows = 3;
constexpr int kRings = 48, kSegments = 80;
constexpr float kRadius = .84f, kFrequency = 12.f, kHeight = .045f;
constexpr std::size_t kBudget = 8u << 20;

// Shallow ribs make the silhouette change readable without shipping a model.
// Vary their phase per page so these are distinct meshes.
MeshData ribbedBall(int index) {
    auto data = sphereMesh(kRadius, kRings, kSegments);
    for (auto& vertex : data.vertices) {
        const auto n = vertex.normal;
        const float phase = kFrequency * n.y + float(index);
        const float r = kRadius + kHeight * std::cos(phase);
        vertex.position = r * n;
        vertex.normal = glm::normalize(r * n + kFrequency * kHeight * std::sin(phase) * (glm::vec3(0, 1, 0) - n.y * n));
    }
    return data;
}

class ClustersSection final : public Section {
    struct Tile {
        glm::vec3 center{};
        MeshStream::Id page{};
        InstanceId instance{};
        bool detailed = false, wanted = false;
    };

public:
    ClustersSection() {
        camera.target = {0, 0.65f, 0};
        camera.pitch = .52f;
        camera.distance = 10;
        camera.minDistance = 5;
        camera.maxDistance = 21;
        settings.clusterLodErrorPixels = 1.5f;
    }

    std::string_view id() const override { return "clusters"; }
    std::string_view title() const override { return "Cluster LOD"; }
    std::string_view about() const override {
        return "Each ball has a cheap base mesh. Move closer to load its ribbed surface. "
               "The renderer can then use fewer triangles where the change is small on screen.";
    }

    Result<void> init(Context& c) override {
        auto& s = m_scene.emplace(c.app.device());
        m_stream.emplace(s, c.app.jobs(),
                         MeshStream::Settings{.preload = 0, .keep = 0, .maxPending = 2, .residentBytes = kBudget});
        auto base = sphereMesh(kRadius, 6, 10);
        m_baseTriangles = base.indices.size() / 3;
        auto mesh = addMesh(s, base);
        if (!mesh) return Error{mesh.error()};
        m_base = *mesh;
        auto floor = addMesh(s, boxMesh({5.45f, .12f, 3.35f}));
        if (!floor) return Error{floor.error()};
        s.addInstance({.mesh = *floor,
                       .material = s.addMaterial({.baseColor = {.055f, .079f, .126f, 1}, .roughness = .6f}),
                       .transform = placed({0, -.12f, 0})});
        m_far = s.addMaterial({.baseColor = {.18f, .24f, .55f, 1}, .roughness = .58f});
        m_near = s.addMaterial({.baseColor = {.025f, .72f, .55f, 1}, .roughness = .35f});
        m_wait = s.addMaterial({.baseColor = {1, .47f, .06f, 1}, .roughness = .5f});
        for (int i = 0; i < kColumns * kRows; ++i) {
            auto& tile = m_tiles[i];
            tile.center = {2.1f * float(i % kColumns - 2), kRadius, 2.1f * float(i / kColumns - 1)};
            tile.page = m_stream->add([i] {
                std::vector<MeshStream::Part> parts;
                parts.push_back({.data = ribbedBall(i), .clusterLod = true});
                return parts;
            });
            tile.instance = s.addInstance({.mesh = m_base, .material = m_far, .transform = placed(tile.center)});
        }
        setDaylight(s, s.addLight({.type = LightType::Directional}), 48, 225, .55f);
        return {};
    }

    void leave(Context&) override {
        // Hidden sections receive no more updates. Release the detail pool now.
        for (auto& tile : m_tiles)
            if (tile.detailed) swap(tile, m_base, false);
        m_stream->update();
    }

    void update(Context& c, double dt) override {
        m_last = c.renderer.stats();
        if (m_auto) {
            m_phase += float(dt) * .43f;
            camera.distance = 10.f - 3.6f * std::sin(m_phase);
        }
        for (auto& tile : m_tiles) {
            const float distance = glm::distance(camera.eye(), tile.center) - m_range;
            tile.wanted = distance <= 0;
            // Drop references before update so out-of-range pages can actually be evicted.
            if (!tile.wanted && tile.detailed) swap(tile, m_base, false);
            m_stream->request(tile.page, distance);
        }
        m_stream->update();
        for (auto& tile : m_tiles) {
            if (tile.detailed) continue;
            const auto meshes = m_stream->meshes(tile.page);
            if (tile.wanted && !meshes.empty())
                swap(tile, meshes.front(), true);
            else
                m_scene->setInstanceMaterial(tile.instance, tile.wanted ? m_wait : m_far);
        }
    }

    void controls(Context&) override {
        ImGui::Checkbox("Auto zoom", &m_auto);
        if (ImGui::SliderFloat("Distance", &camera.distance, 5, 21, "%.1f m")) m_auto = false;
        ImGui::SliderFloat("Load within", &m_range, 5, 18, "%.1f m");
        ImGui::Spacing();
        ImGui::TextColored({.59f, .69f, 1, 1}, "Blue   Base mesh");
        ImGui::TextColored({1, .71f, .32f, 1}, "Gold   Waiting for detail");
        ImGui::TextColored({.24f, .95f, .77f, 1}, "Mint   Detail loaded");
        const auto& pages = m_stream->stats();
        ImGui::Text("Pages   %u / %d", pages.resident, kColumns * kRows);
        ImGui::ProgressBar(float(pages.bytes) / float(kBudget), {-1, 0}, "");
        ImGui::Text("Detail   %.2f / 8 MiB", double(pages.bytes) / 1048576.);
        ImGui::Text("Loaded %u   Evicted %u", pages.uploads, pages.evictions);
        ImGui::Separator();
        ImGui::TextWrapped("Raise the error to simplify the mint balls. Zero restores all triangles.");
        ImGui::SliderFloat("Error", &settings.clusterLodErrorPixels, 0, 15, "%.1f px");
        if (ImGui::Button("Original")) settings.clusterLodErrorPixels = 0;
        ImGui::SameLine();
        if (ImGui::Button("Simplify")) settings.clusterLodErrorPixels = 6;
        if (m_last.clusterLodInput) {
            ImGui::Text("Detail triangles");
            ImGui::Text("%llu / %llu", (unsigned long long)m_last.clusterLodDrawn,
                        (unsigned long long)m_last.clusterLodInput);
            ImGui::ProgressBar(float(m_last.clusterLodDrawn) / float(m_last.clusterLodInput), {-1, 0});
            ImGui::Text("Coarse clusters   %u", m_last.clusterLodProxies);
        } else if (pages.resident)
            ImGui::Text("Full detail   %u triangles", pages.resident * kRings * kSegments * 2u);
        else
            ImGui::Text("Base only   %d triangles each", int(m_baseTriangles));
    }

    Scene& scene() override { return *m_scene; }
    std::optional<double> value(std::string_view name) const override {
        if (name == "detail_pages") return m_stream->stats().resident;
        if (name == "detail_failures") return m_stream->stats().failures;
        if (name == "detail_evictions") return m_stream->stats().evictions;
        if (name == "detail_proxies") return m_last.clusterLodProxies;
        return std::nullopt;
    }
    bool set(Context&, std::string_view name, std::string_view value) override {
        auto v = parseFloat(value);
        if (!v) return false;
        if (name == "detail_distance" && *v >= 5 && *v <= 21) {
            m_auto = false;
            camera.distance = *v;
            return true;
        }
        if (name == "detail_error" && *v >= 0 && *v <= 15) {
            settings.clusterLodErrorPixels = *v;
            return true;
        }
        return false;
    }
    void shutdown(Context&) override {
        for (auto& tile : m_tiles) m_scene->removeInstance(tile.instance);
        m_stream.reset();
        m_scene.reset();
    }

private:
    void swap(Tile& tile, MeshId mesh, bool detailed) {
        m_scene->removeInstance(tile.instance);
        tile.instance = m_scene->addInstance(
            {.mesh = mesh, .material = detailed ? m_near : m_far, .transform = placed(tile.center)});
        tile.detailed = detailed;
    }
    std::optional<Scene> m_scene;
    std::optional<MeshStream> m_stream;
    MeshId m_base{};
    MaterialId m_far{}, m_near{}, m_wait{};
    std::array<Tile, kRows * kColumns> m_tiles{};
    std::size_t m_baseTriangles = 0;
    RenderStats m_last{};
    bool m_auto = true;
    float m_phase = 0, m_range = 10.f;
};
} // namespace
std::unique_ptr<Section> makeClustersSection() { return std::make_unique<ClustersSection>(); }
} // namespace demo
