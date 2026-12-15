#include <quench/render/MeshStream.h>

#include <quench/core/Log.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace quench::render {

namespace {
constexpr float kAbsent = std::numeric_limits<float>::infinity();
}

struct MeshStream::Entry {
    Build build;
    float distance = kAbsent;
    Job job;
    std::shared_ptr<std::vector<Part>> result;
    std::vector<MeshId> meshes;
    std::size_t bytes = 0;
    bool failed = false;
};

MeshStream::MeshStream(Scene& scene, JobSystem& jobs, Settings settings)
    : m_scene(scene), m_jobs(jobs), m_settings(settings) {
    m_settings.preload = std::max(0.f, settings.preload);
    m_settings.keep = std::max(m_settings.preload, settings.keep);
    m_settings.maxPending = std::max(1u, settings.maxPending);
}

MeshStream::~MeshStream() {
    for (auto& entry : m_entries) release(entry);
}

MeshStream::Id MeshStream::add(Build build) {
    if (!build) return 0;
    m_entries.emplace_back().build = std::move(build);
    return Id(m_entries.size());
}

void MeshStream::request(Id id, float metresToBoundary) {
    if (!id || id > m_entries.size()) return;
    auto& entry = m_entries[id - 1];
    entry.distance = std::min(entry.distance, metresToBoundary);
}

std::span<const MeshId> MeshStream::meshes(Id id) const {
    if (!id || id > m_entries.size()) return {};
    return m_entries[id - 1].meshes;
}

bool MeshStream::release(Entry& entry) {
    if (entry.meshes.empty()) return false;
    for (auto mesh : entry.meshes)
        if (m_scene.meshUsers(mesh)) return false;
    for (auto mesh : entry.meshes) m_scene.removeMesh(mesh);
    entry.meshes.clear();
    m_stats.bytes -= entry.bytes;
    --m_stats.resident;
    ++m_stats.evictions;
    return true;
}

void MeshStream::upload(Entry& entry, std::size_t bytes) {
    for (const auto& part : *entry.result) {
        auto desc = part.data.desc("streamed mesh");
        desc.computeDeformation = part.computeDeformation;
        auto mesh = m_scene.addMesh(desc);
        if (!mesh) {
            log::warning("render", "Mesh stream upload failed: {}", mesh.error());
            for (auto id : entry.meshes) m_scene.removeMesh(id);
            entry.meshes.clear();
            break;
        }
        if (part.shadowProxy) m_scene.setShadowMesh(*mesh, part.shadowProxy, part.shadowTexelSize);
        entry.meshes.push_back(*mesh);
    }
    if (entry.meshes.empty()) {
        if (entry.result->empty()) log::warning("render", "Mesh stream builder returned no parts");
        entry.failed = true;
        ++m_stats.failures;
    } else {
        entry.bytes = bytes;
        m_stats.bytes += bytes;
        ++m_stats.resident;
        ++m_stats.uploads;
    }
    entry.result.reset();
    entry.job = {};
    --m_stats.pending;
}

void MeshStream::update() {
    m_queue.clear();
    m_stats.wanted = 0;
    for (Id i = 0; i < m_entries.size(); ++i) {
        auto& entry = m_entries[i];
        if (entry.distance > m_settings.keep) {
            entry.failed = false;
            release(entry);
        }
        // A camera cut can make an outstanding request obsolete. Keep counting the job
        // against maxPending until it finishes, then discard its data without uploading.
        if (entry.distance > m_settings.preload) {
            if (entry.result && entry.job.done()) {
                entry.result.reset();
                entry.job = {};
                --m_stats.pending;
            }
        } else {
            ++m_stats.wanted;
            if (entry.meshes.empty() && !entry.failed) m_queue.push_back(i);
        }
    }
    std::sort(m_queue.begin(), m_queue.end(), [&](Id a, Id b) {
        const float x = m_entries[a].distance, y = m_entries[b].distance;
        return x == y ? a < b : x < y;
    });
    std::size_t used = 0;
    for (auto i : m_queue) {
        auto& entry = m_entries[i];
        if (!entry.result || !entry.job.done()) continue;
        std::size_t bytes = 0;
        for (const auto& part : *entry.result)
            bytes += part.data.vertices.size() * sizeof(Vertex) + part.data.indices.size() * sizeof(std::uint32_t);
        if (used && used + bytes > m_settings.uploadBytes) break;
        upload(entry, bytes);
        used += bytes;
    }
    for (auto i : m_queue) {
        if (m_stats.pending >= m_settings.maxPending) break;
        auto& entry = m_entries[i];
        if (entry.result || !entry.meshes.empty() || entry.failed) continue;
        entry.result = std::make_shared<std::vector<Part>>();
        entry.job = m_jobs.run([build = entry.build, result = entry.result] { *result = build(); }, JobPriority::Low);
        ++m_stats.pending;
    }
    for (auto& entry : m_entries) entry.distance = kAbsent;
}

} // namespace quench::render
