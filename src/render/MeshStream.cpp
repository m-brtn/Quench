#include <quench/render/MeshStream.h>

#include "ClusterLod.h"
#include "SceneImpl.h"

#include <quench/assets/Model.h>
#include <quench/core/FileSystem.h>
#include <quench/core/Log.h>

#include <cmath>
#include <glm/geometric.hpp>

#include <algorithm>
#include <limits>
#include <utility>

namespace quench::render {

namespace {
constexpr float kAbsent = std::numeric_limits<float>::infinity();
}

struct MeshStream::Entry {
    Build build;
    std::shared_ptr<detail::PageDemand> demand;
    float distance = kAbsent;
    Job job;
    struct Prepared {
        std::vector<Part> parts;
        std::vector<std::shared_ptr<detail::ClusterTree>> trees;
        std::size_t bytes = 0;
    };
    std::shared_ptr<Prepared> result;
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

Result<std::vector<MeshStream::Page>> MeshStream::bakePages(const MeshData& source, std::uint32_t trianglesPerPage) {
    if (trianglesPerPage < 512 || source.indices.size() % 3 || source.indices.empty() ||
        std::ranges::any_of(source.indices, [&](auto i) { return i >= source.vertices.size(); }))
        return Error{"invalid mesh page size or triangle list"};
    const auto tree = detail::buildClusterLod(source.vertices, source.indices);
    if (!tree) {
        if (source.indices.size() > 512 * 3) return Error{"cannot construct mesh page hierarchy"};
        return std::vector<Page>{{.fallback = source}};
    }
    // Local remaps allow individual pages to upload without a global vertex buffer.
    // The full index prefix is in left-to-right leaf order. Proxies lock open borders.
    std::vector<Page> pages;
    std::vector<std::uint32_t> remap(source.vertices.size(), ~0u);
    const auto gather = [&](std::uint32_t first, std::uint32_t count) {
        MeshData out;
        out.indices.reserve(count);
        const auto indices = std::span(tree->indices).subspan(first, count);
        for (auto index : indices) {
            if (remap[index] == ~0u) {
                remap[index] = std::uint32_t(out.vertices.size());
                out.vertices.push_back(source.vertices[index]);
            }
            out.indices.push_back(remap[index]);
        }
        for (auto index : indices) remap[index] = ~0u;
        return out;
    };
    std::uint32_t first = 0;
    for (std::size_t i = 0; i < tree->nodes.size();) {
        const auto& node = tree->nodes[i];
        if (node.left && node.fullCount / 3 > trianglesPerPage) {
            ++i;
            continue;
        }
        Page& page = pages.emplace_back();
        page.center = node.center;
        page.radius = glm::length(node.halfExtent);
        if (node.count && node.count < node.fullCount) {
            page.fallback = gather(node.first, node.count);
            page.error = node.error;
            auto data = gather(first, node.fullCount);
            assets::ModelData model;
            model.materials.emplace_back();
            auto& mesh = model.meshes.emplace_back();
            mesh.boundsMin = model.boundsMin = node.center - node.halfExtent;
            mesh.boundsMax = model.boundsMax = node.center + node.halfExtent;
            mesh.indices = std::move(data.indices);
            mesh.lods.push_back({0, node.fullCount, 0});
            mesh.vertices.reserve(data.vertices.size());
            for (const auto& v : data.vertices)
                mesh.vertices.push_back({v.position, v.normal, v.uv, v.color, v.tangent});
            auto bytes = assets::writeModel(model);
            if (!bytes) return Error{bytes.error()};
            page.detail = std::move(*bytes);
        } else {
            page.fallback = gather(first, node.fullCount);
        }
        first += node.fullCount;
        // Preorder layout: the rightmost leaf ends this subtree.
        while (tree->nodes[i].right) i = tree->nodes[i].right;
        ++i;
    }
    return pages;
}

MeshStream::Id MeshStream::addPage(std::string assetPath) {
    if (assetPath.empty()) return 0;
    return add([path = std::move(assetPath)] {
        std::vector<Part> parts;
        auto file = fs::readAsset(path);
        if (!file) return parts;
        auto model = assets::readModel(*file);
        if (!model || model->meshes.size() != 1) return parts;
        auto& mesh = model->meshes.front();
        if (mesh.skin >= 0 || !mesh.morphTargets.empty() || mesh.lods.size() != 1 || mesh.lods.front().firstIndex ||
            mesh.lods.front().indexCount != mesh.indices.size())
            return parts;
        auto& part = parts.emplace_back();
        part.clusterLod = true;
        part.data.indices = std::move(mesh.indices);
        part.data.vertices.reserve(mesh.vertices.size());
        for (const auto& v : mesh.vertices)
            part.data.vertices.push_back({v.position, v.normal, v.uv, v.color, v.tangent});
        return parts;
    });
}

void MeshStream::requestPage(Id id, const Page& page, glm::vec3 eye, float pixelScale, float tolerance) {
    if (!(page.error > 0) || !(pixelScale > 0) || !(tolerance > 0)) return;
    request(id, glm::distance(eye, page.center) - page.radius - page.error * pixelScale / tolerance);
}

void MeshStream::bindCluster(InstanceId instance, const Page& page, bool detailed, Id automatic) {
    auto* entry = m_scene.m_impl->instances.get(instance);
    if (!entry) return;
    if (automatic > m_entries.size() || !(page.error > 0) || !(page.radius >= 0)) {
        m_scene.m_impl->unbindPage(*entry);
        return;
    }
    auto& roots = m_scene.m_impl->pageRoots;
    m_scene.m_impl->invalidatePages();
    if (!entry->page) {
        roots.emplace_back();
        entry->page = std::uint32_t(roots.size());
    }
    auto& root = roots[entry->page - 1];
    auto& scene = *m_scene.m_impl;
    if (root.demand) scene.changePage(root);
    if (automatic) {
        auto& demand = m_entries[automatic - 1].demand;
        if (!demand) demand = std::make_shared<detail::PageDemand>();
        root.demand = demand;
    } else {
        root.demand = std::make_shared<detail::PageDemand>();
    }
    scene.changePage(root);
    root.owner = instance;
    root.visible = entry->desc.visible;
    root.detailed = detailed;
    root.localCenter = page.center;
    root.localRadius = page.radius;
    root.localError = page.error;
    root.place(entry->desc.transform);
}

bool MeshStream::clusterWanted(InstanceId instance) const {
    const auto& scene = *m_scene.m_impl;
    const auto* entry = scene.instances.get(instance);
    return entry && entry->page && scene.selectedPage(entry->page) > 0;
}

bool MeshStream::setClusterMesh(InstanceId instance, MeshId mesh, bool detailed) {
    auto& scene = *m_scene.m_impl;
    auto* entry = scene.instances.get(instance);
    auto* next = scene.meshes.get(mesh);
    if (!entry || !entry->page || !next || detail::deformed(*next)) return false;
    auto* old = scene.meshes.get(entry->desc.mesh);
    if (!old || detail::deformed(*old)) return false;
    --old->users;
    ++next->users;
    entry->desc.mesh = mesh;
    entry->center = next->center;
    entry->radius = next->radius;
    entry->rayStructure = {};
    auto& root = scene.pageRoots[entry->page - 1];
    if (root.detailed != detailed) {
        root.detailed = detailed;
        ++scene.pageVersion;
    }
    return true;
}

bool MeshStream::requestCluster(Id id, InstanceId instance) {
    if (!id || id > m_entries.size()) return false;
    const auto* entry = m_scene.m_impl->instances.get(instance);
    if (!entry || !entry->page) return false;
    const float priority = m_scene.m_impl->selectedPage(entry->page);
    if (!(priority > 0)) return false;
    // Negative distances only order required jobs. Merge shared requests by largest pixel error.
    request(id, -priority);
    return true;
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
    for (std::size_t i = 0; i < entry.result->parts.size(); ++i) {
        const auto& part = entry.result->parts[i];
        auto desc = part.data.desc("streamed mesh");
        desc.computeDeformation = part.computeDeformation;
        auto* tree = entry.result->trees[i].get();
        const auto reserved = tree ? tree->gpuNodeBytes() : 0;
        auto mesh = m_scene.addMeshImpl(desc, tree);
        if (tree && !tree->gpuNodeBytes()) bytes -= reserved;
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
        if (entry.result->parts.empty()) log::warning("render", "Mesh stream builder returned no parts");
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
    m_stats.wanted = m_stats.deferred = 0;
    std::vector<Id> cold;
    for (Id i = 0; i < m_entries.size(); ++i) {
        auto& entry = m_entries[i];
        if (entry.demand && entry.demand->priority > 0)
            entry.distance = std::min(entry.distance, -entry.demand->priority);
        if (entry.distance > m_settings.keep) {
            entry.failed = false;
            release(entry);
        }
        if (m_settings.residentBytes && !entry.meshes.empty() && entry.distance > 0) cold.push_back(i);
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
    // Prefer nearby requests. A live instance pins the complete page, even under pressure.
    std::sort(cold.begin(), cold.end(), [&](Id a, Id b) {
        const auto x = m_entries[a].distance, y = m_entries[b].distance;
        return x == y ? a < b : x < y;
    });
    std::size_t used = 0;
    for (auto i : m_queue) {
        auto& entry = m_entries[i];
        if (!entry.result || !entry.job.done()) continue;
        const auto bytes = entry.result->bytes;
        if (used && used + bytes > m_settings.uploadBytes) break;
        if (const auto cap = m_settings.residentBytes) {
            if (bytes > cap) {
                // A page that cannot ever fit must not hold a worker slot or evict its neighbours.
                entry.failed = true;
                entry.result.reset();
                entry.job = {};
                --m_stats.pending;
                ++m_stats.failures;
                continue;
            }
            while (m_stats.bytes > cap - bytes && !cold.empty()) {
                auto& victim = m_entries[cold.back()];
                if (victim.distance <= entry.distance) break;
                cold.pop_back();
                release(victim);
            }
            if (m_stats.bytes > cap - bytes) {
                ++m_stats.deferred;
                continue;
            }
        }
        upload(entry, bytes);
        used += bytes;
    }
    if (m_stats.deferred && m_stats.pending >= m_settings.maxPending) {
        const auto waiting = std::ranges::find_if(m_queue, [&](Id i) {
            const auto& e = m_entries[i];
            return !e.result && e.meshes.empty() && !e.failed;
        });
        if (waiting != m_queue.end()) {
            for (auto i = m_queue.rbegin(); i != m_queue.rend(); ++i) {
                auto& e = m_entries[*i];
                if (e.distance <= m_entries[*waiting].distance) break;
                if (!e.result || !e.job.done()) continue;
                e.result.reset();
                e.job = {};
                --m_stats.pending;
                break;
            }
        }
    }
    for (auto i : m_queue) {
        if (m_stats.pending >= m_settings.maxPending) break;
        auto& entry = m_entries[i];
        if (entry.result || !entry.meshes.empty() || entry.failed) continue;
        entry.result = std::make_shared<Entry::Prepared>();
        entry.job = m_jobs.run(
            [build = entry.build, result = entry.result] {
                result->parts = build();
                result->trees.resize(result->parts.size());
                for (std::size_t k = 0; k < result->parts.size(); ++k) {
                    const auto& part = result->parts[k];
                    const auto& data = part.data;
                    auto& tree = result->trees[k];
                    // A failed recipe still follows Scene's normal validation and error reporting.
                    if (part.clusterLod && !part.computeDeformation && data.indices.size() % 3 == 0 &&
                        std::ranges::all_of(data.indices, [&](auto v) { return v < data.vertices.size(); }))
                        tree = detail::buildClusterLod(data.vertices, data.indices);
                    result->bytes += data.vertices.size() * sizeof(Vertex) +
                                     (tree ? tree->uploadBytes() : data.indices.size() * sizeof(std::uint32_t));
                }
            },
            JobPriority::Low);
        ++m_stats.pending;
    }
    for (auto& entry : m_entries) entry.distance = kAbsent;
}

} // namespace quench::render
