#pragma once

#include <quench/core/Jobs.h>
#include <quench/render/MeshBuilder.h>

#include <functional>
#include <memory>
#include <span>
#include <string>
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
        bool clusterLod = false;     // prepare the hierarchy on the build worker, including upload budget accounting
        std::size_t sourceBytes = 0; // file size before decoding
    };
    using Build = std::function<std::vector<Part>()>;
    struct Settings {
        float preload = 20;                 // metres outside the detail boundary
        float keep = 30;                    // unloading distance outside the same boundary
        unsigned maxPending = 4;            // includes completed jobs waiting for upload
        std::size_t uploadBytes = 8u << 20; // per update, one oversized group can always progress
        std::size_t residentBytes = 0;      // hard published payload cap, zero for unlimited
    };
    struct Stats {
        std::size_t bytes = 0;                // published vertex, index and tree payload, excluding allocator padding
        std::uint64_t sourceBytes = 0;        // cumulative encoded bytes of published pages
        unsigned splits = 0, refinements = 0; // cumulative branch expansions and child upgrades
        unsigned resident = 0, pending = 0, wanted = 0;
        unsigned deferred = 0;                             // this update, waiting for residency space
        unsigned uploads = 0, evictions = 0, failures = 0; // cumulative
    };

    // Scene and jobs must outlive the stream. Remove instances before shutdown. Meshes still in
    // use at destruction stay with the scene.
    MeshStream(Scene& scene, JobSystem& jobs, Settings settings);
    ~MeshStream();
    MeshStream(const MeshStream&) = delete;
    MeshStream& operator=(const MeshStream&) = delete;

    Id add(Build build);

    // Offline split of one rigid triangle list. Save each nonempty detail blob as its own
    // .qmodel. Keep the fallback and bounds with the scene, using the same material for both.
    struct Page {
        MeshData fallback;
        glm::vec3 center{};
        float radius = 0, error = 0; // object-space metres
        std::vector<std::uint8_t> detail;
    };
    static Result<std::vector<Page>> bakePages(const MeshData& source, std::uint32_t trianglesPerPage = 4096);
    // Register just a path. No file read until this page is requested. The caller owns
    // fallback instances and switches them when meshes(id) becomes nonempty.
    Id addPage(std::string assetPath, unsigned parts = 1);
    // Bake an optional pair of spatial children below an existing page. The returned
    // branch payload contains both proxies, or one terminal mesh when splitting would
    // not reduce error and cost. Store each child detail separately.
    struct Branch {
        std::vector<std::uint8_t> payload;
        std::vector<Page> children;
    };
    static Result<Branch> bakeBranch(const Page& page);
    struct Child {
        Page bounds;
        Id id = 0;
    };
    // After update(), apply a two-part branch to a bound fallback. Until both proxies
    // are available keep the parent visible. Children then refine independently.
    bool updateBranch(InstanceId instance, Id parent, std::span<const Child> children);
    // Eye in object space. Pixel scale is half the render height times the vertical projection scale.
    void requestPage(Id id, const Page& page, glm::vec3 eye, float pixelScale, float tolerance);

    // Attach a baked subtree root to a rigid placement, on both fallback and detail instances.
    // The renderer evaluates bounds and error independently of the resident mesh. No payload is copied.
    // Pass a stream ID for automatic requests, shared priority reduction and clusterWanted().
    void bindCluster(InstanceId instance, const Page& page, bool detailed = false, Id automatic = 0);
    // False also for a page that is still needed when one needed far more waits for its place in a full pool.
    bool clusterWanted(InstanceId instance) const;
    // Swap rigid geometry without changing the feedback slot while GPU work is in flight.
    bool setClusterMesh(InstanceId instance, MeshId mesh, bool detailed);
    // Before update(), submit the latest completed selection per placement. True means use
    // detail as soon as meshes(id) is ready. Multiple placements may share one stream ID.
    bool requestCluster(Id id, InstanceId instance);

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
    void makeRoom(const Entry& waiting);
    Scene& m_scene;
    JobSystem& m_jobs;
    Settings m_settings;
    Stats m_stats;
    std::vector<Entry> m_entries;
    std::vector<Id> m_queue;
};

} // namespace quench::render
