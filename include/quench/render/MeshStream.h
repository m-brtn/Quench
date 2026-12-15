#pragma once

#include <quench/core/Jobs.h>
#include <quench/render/MeshBuilder.h>

#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace quench::render {

// A shared pool of rigid, procedural meshes. All calls are on the scene thread. Only Build runs on
// the job system: capture a self-contained recipe by value, as it can outlive the stream.
class MeshStream {
public:
    using Id = std::uint32_t; // local to one stream, zero is empty
    struct Part {
        MeshData data;
        MeshId shadowProxy{}; // optional, owned by the caller for the lifetime of the stream
        float shadowTexelSize = 0;
        bool computeDeformation = false;
    };
    using Build = std::function<std::vector<Part>()>;
    struct Settings {
        float preload = 20;                 // metres outside the detail boundary
        float keep = 30;                    // unloading distance outside the same boundary
        unsigned maxPending = 4;            // includes completed jobs waiting for upload
        std::size_t uploadBytes = 8u << 20; // per update, one oversized group can always progress
    };
    struct Stats {
        std::size_t bytes = 0; // resident vertex and index payload, excluding allocator padding
        unsigned resident = 0, pending = 0, wanted = 0;
        unsigned uploads = 0, evictions = 0, failures = 0; // cumulative
    };

    // Scene and jobs must outlive the stream. Remove instances before shutdown. Meshes still in
    // use at destruction stay with the scene.
    MeshStream(Scene& scene, JobSystem& jobs, Settings settings);
    ~MeshStream();
    MeshStream(const MeshStream&) = delete;
    MeshStream& operator=(const MeshStream&) = delete;

    Id add(Build build);
    // Call for every potential user each frame. Negative or zero means required now. The smallest
    // distance wins. Unrequested groups are eligible for eviction once all their instances are gone.
    void request(Id id, float metresToBoundary);
    // Consume this frame's requests and publish complete groups. Never waits for a job.
    // Without workers the host must pump JobSystem::runFor (App's asset manager already does).
    void update();
    // Borrowed until the next update. Empty while unloaded, pending or failed. Keep a fallback
    // visible until ready. A failed group can retry after leaving the keep range.
    std::span<const MeshId> meshes(Id id) const;
    const Stats& stats() const { return m_stats; }

private:
    struct Entry;
    bool release(Entry& entry);
    void upload(Entry& entry, std::size_t bytes);
    Scene& m_scene;
    JobSystem& m_jobs;
    Settings m_settings;
    Stats m_stats;
    std::vector<Entry> m_entries;
    std::vector<Id> m_queue;
};

} // namespace quench::render
