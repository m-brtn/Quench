#include "GpuTest.h"

#include <quench/render/MeshStream.h>

using namespace quench;
using namespace quench::render;

namespace {
std::vector<MeshStream::Part> pairOfMeshes() { return {{boxMesh(glm::vec3(1.f))}, {planeMesh(glm::vec2(1.f))}}; }
} // namespace

QUENCH_TEST(mesh_stream_cluster_lod) {
    QUENCH_GPU_DEVICE(device);
    Scene scene(device, true);
    JobSystem jobs({.workerThreads = 0});
    MeshStream stream(scene, jobs, {});
    const auto source = sphereMesh(1, 32, 64);
    const auto stride = device.caps().indexedCommandLists ? 44u : sizeof(Vertex);
    const auto base = source.vertices.size() * stride + source.indices.size() * sizeof(std::uint32_t);
    const auto id = stream.add([&] { return std::vector<MeshStream::Part>{{.data = source, .clusterLod = true}}; });
    stream.request(id, 0);
    stream.update();
    jobs.waitAll();
    stream.request(id, 0);
    stream.update();
    REQUIRE(stream.meshes(id).size() == 1, "streamed LOD ready");
    CHECK(stream.stats().bytes > base, "extra proxy indices included in the budget");
    const auto measured = stream.stats().bytes;
    stream.update();
    CHECK(stream.stats().bytes == 0 && stream.stats().evictions == 1, "cluster residency released");
    // Values outside the finite half range require the original layout.
    auto hdr = source;
    hdr.vertices.front().color.r = 70000.f;
    const auto wide = stream.add([&] { return std::vector<MeshStream::Part>{{.data = hdr, .clusterLod = true}}; });
    for (int i = 0; i < 2; ++i) {
        stream.request(wide, 0);
        stream.update();
        jobs.waitAll();
    }
    CHECK(stream.stats().bytes == measured + source.vertices.size() * (sizeof(Vertex) - stride),
          "exact stride savings");
}

QUENCH_TEST(mesh_stream_residency_pressure) {
    QUENCH_GPU_DEVICE(device);
    Scene scene(device);
    JobSystem jobs({.workerThreads = 0});
    const auto plane = planeMesh(glm::vec2(1.f));
    const auto bytes = plane.vertices.size() * sizeof(Vertex) + plane.indices.size() * sizeof(std::uint32_t);
    MeshStream stream(scene, jobs, {.residentBytes = bytes});
    const auto one = [&] { return std::vector<MeshStream::Part>{{plane}}; };
    const auto a = stream.add(one), b = stream.add(one), large = stream.add(pairOfMeshes);
    stream.request(a, 0);
    stream.update();
    jobs.waitAll();
    stream.request(a, 0);
    stream.update();
    REQUIRE(stream.meshes(a).size() == 1, "initial page");
    auto instance = scene.addInstance({.mesh = stream.meshes(a).front(), .material = scene.addMaterial({})});
    auto update = [&] {
        stream.request(a, 5);
        stream.request(b, 0);
        stream.request(large, 1);
        stream.update();
        CHECK(stream.stats().bytes <= bytes, "hard published page budget");
    };
    update();
    jobs.waitAll();
    update();
    CHECK(stream.stats().failures == 1 && stream.stats().deferred == 1 && stream.meshes(b).empty(),
          "oversize rejected and referenced page pinned");
    scene.removeInstance(instance);
    update();
    CHECK(stream.stats().evictions == 1 && stream.meshes(a).empty() && stream.meshes(b).size() == 1,
          "nearer page replaces cold page");
}

QUENCH_TEST(mesh_stream_shared_lifetime) {
    QUENCH_GPU_DEVICE(device);
    Scene scene(device);
    JobSystem jobs({.workerThreads = 0});
    MeshStream stream(scene, jobs, {.preload = 4, .keep = 8, .maxPending = 1});
    auto a = stream.add(pairOfMeshes);
    auto b = stream.add(pairOfMeshes);
    stream.request(a, 2);
    stream.request(b, -1);
    stream.request(b, 100);
    stream.update();
    CHECK(stream.stats().pending == 1 && stream.meshes(b).empty(), "bounded queue");
    jobs.waitAll();
    stream.request(a, 2);
    stream.request(b, 3);
    stream.update();
    REQUIRE(stream.meshes(b).size() == 2, "nearest demand wins, both parts ready");
    CHECK(stream.meshes(a).empty() && stream.stats().pending == 1, "other group queued");
    auto first = stream.meshes(b)[0], second = stream.meshes(b)[1];
    jobs.waitAll();
    stream.request(b, 7);
    stream.update();
    CHECK(stream.stats().uploads == 1 && stream.stats().pending == 0, "discard stale work");
    REQUIRE(stream.meshes(b).size() == 2, "keep across the preload boundary");
    auto instance = scene.addInstance({.mesh = second, .material = scene.addMaterial({})});
    stream.update();
    CHECK(scene.contains(first) && scene.contains(second), "one live part protects the group");
    scene.removeInstance(instance);
    stream.update();
    CHECK(!scene.contains(first) && !scene.contains(second) && stream.stats().bytes == 0, "unloaded");
    stream.request(b, 0);
    stream.update();
    jobs.waitAll();
    stream.request(b, 0);
    stream.update();
    CHECK(stream.stats().uploads == 2 && stream.stats().evictions == 1 && stream.stats().resident == 1, "reloaded");
}

QUENCH_TEST(mesh_stream_budget_and_failure) {
    QUENCH_GPU_DEVICE(device);
    Scene scene(device);
    JobSystem jobs({.workerThreads = 0});
    {
        MeshStream stream(scene, jobs, {.uploadBytes = 1});
        auto a = stream.add(pairOfMeshes);
        auto b = stream.add(pairOfMeshes);
        auto bad = stream.add([] {
            auto parts = pairOfMeshes();
            parts.back().data.indices.clear();
            return parts;
        });
        auto step = [&] {
            for (auto id : {a, b, bad}) stream.request(id, 0);
            stream.update();
        };
        step();
        jobs.waitAll();
        step();
        CHECK(stream.stats().resident == 1 && stream.stats().pending == 2, "one oversized upload");
        step();
        CHECK(stream.stats().resident == 2 && stream.stats().pending == 1, "second oversized upload");
        step();
        step();
        CHECK(stream.meshes(bad).empty() && stream.stats().failures == 1 && stream.stats().pending == 0,
              "failed second part rolls back without a retry loop");
        stream.update();
        stream.request(bad, 0);
        stream.update();
        CHECK(stream.stats().pending == 1, "a new visit retries");
    }
    jobs.waitAll(); // A pending recipe can finish safely after teardown.
}
