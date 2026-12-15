#include "GpuTest.h"

#include "core/Platform.h"
#include "render_shaders.h"

#include <quench/gpu/CommandBuffer.h>

#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

using namespace quench;
using namespace quench::gpu;
using test::Rgba8;

namespace {

constexpr std::uint32_t kSize = 32;

// A unit quad in the xy plane at z, centered on the origin: two triangles.
std::array<float, 12> quad(float z) { return {-0.5f, -0.5f, z, 0.5f, -0.5f, z, 0.5f, 0.5f, z, -0.5f, 0.5f, z}; }
constexpr std::uint32_t kQuadIndices[] = {0, 1, 2, 0, 2, 3};

std::array<float, 12> translation(float x, float y, float z) {
    return {1.0f, 0.0f, 0.0f, x, 0.0f, 1.0f, 0.0f, y, 0.0f, 0.0f, 1.0f, z};
}

// The ray_fs pixel at target position x, y: hit, instance id, distance (m).
struct Hit {
    bool hit;
    int id;
    float distance;
};
Hit hitAt(const std::vector<Rgba8>& pixels, std::uint32_t x, std::uint32_t y) {
    const Rgba8 p = pixels[y * kSize + x];
    return {p.r > 127, p.g, float(p.b) / 255.0f * 20.0f};
}

struct RayScene {
    Buffer vertices;
    Buffer indices;
    Texture target;
    GraphicsPipeline pipeline;
};

// The mesh in buffers, the target and a pipeline of fullscreen_vs and the fragment shader; empty on failure.
std::optional<RayScene> rayScene(Device& device, std::span<const float> vertices,
                                 std::span<const std::uint32_t> indices, const ShaderBlob* fragment) {
    Result<Buffer> vb =
        device.createBuffer({.usage = BufferUsage::Vertex, .size = std::uint32_t(vertices.size_bytes())});
    Result<Buffer> ib = device.createBuffer({.usage = BufferUsage::Index, .size = std::uint32_t(indices.size_bytes())});
    Result<Texture> target =
        device.createTexture({.usage = TextureUsage::ColorTarget, .width = kSize, .height = kSize});
    const ColorTargetDesc color{.format = TextureFormat::Rgba8Unorm};
    Result<GraphicsPipeline> pipeline = device.createPipeline({.vertexShader = shaders::render.find("fullscreen_vs"),
                                                               .fragmentShader = fragment,
                                                               .colorTargets = {&color, 1}});
    if (!vb || !ib || !target || !pipeline || !device.upload(*vb, 0, std::as_bytes(vertices)) ||
        !device.upload(*ib, 0, std::as_bytes(indices)))
        return std::nullopt;
    return RayScene{std::move(*vb), std::move(*ib), std::move(*target), std::move(*pipeline)};
}

// Traces ray_fs against the top level and reads the target back.
std::vector<Rgba8> trace(Device& device, RayScene& s, const AccelerationStructure& top) {
    CommandBuffer commands = device.acquireCommandBuffer();
    RenderPass pass = commands.beginRenderPass(ColorTarget{.texture = s.target});
    pass.bindPipeline(s.pipeline);
    pass.bindAccelerationStructure(ShaderStage::Fragment, 0, top);
    pass.draw(3);
    pass.end();
    if (Result<void> r = commands.submit(); !r) return {};
    return test::readRgba8(device, s.target);
}

} // namespace

QUENCH_TEST(ray_tracing_caps) {
    QUENCH_GPU_DEVICE(device);
    const Caps& caps = device.caps();
    std::printf("  rayTracing %d, spatialUpscaling %d, temporalUpscaling %d, denoisedUpscaling %d\n", caps.rayTracing,
                caps.spatialUpscaling, caps.temporalUpscaling, caps.denoisedUpscaling);
    if (caps.backend == Backend::SdlGpu)
        CHECK((!caps.rayTracing || caps.driver == "direct3d12" || caps.driver == "vulkan") && !caps.spatialUpscaling &&
                  !caps.temporalUpscaling && !caps.denoisedUpscaling,
              "unexpected SDL GPU ray tracing or upscaling capability");
    // The Mac's GPU (Apple silicon) has both; the iOS Simulator has neither (no MetalFX in its SDK).
    if (caps.backend == Backend::Metal && QUENCH_PLATFORM_MACOS)
        CHECK(caps.rayTracing && caps.spatialUpscaling && caps.temporalUpscaling, "no ray tracing or MetalFX");
    if (!caps.rayTracing) {
        Result<AccelerationStructure> as = device.createAccelerationStructure({.vertexCount = 4, .triangleCount = 2});
        CHECK(!as, "an acceleration structure without Caps::rayTracing");
    }
    if (!caps.temporalUpscaling) {
        Result<Upscaler> u =
            device.createUpscaler({.inputWidth = 16, .inputHeight = 16, .outputWidth = 32, .outputHeight = 32});
        CHECK(!u, "an upscaler without Caps::temporalUpscaling");
    }
    if (!caps.denoisedUpscaling) {
        Result<Upscaler> u = device.createUpscaler({.type = UpscalerType::TemporalDenoised,
                                                    .inputWidth = 16,
                                                    .inputHeight = 16,
                                                    .outputWidth = 32,
                                                    .outputHeight = 32});
        CHECK(!u, "a denoised upscaler without Caps::denoisedUpscaling");
    }
}

// Two instances of one bottom level at different depths; the top level is built again with one of them moved.
QUENCH_TEST(ray_query_instances) {
    QUENCH_GPU_DEVICE(device);
    if (!device.caps().rayTracing) QUENCH_SKIP("no ray tracing (gpu::Caps::rayTracing)");
    const ShaderBlob* rayFs = shaders::render.find("ray_fs");
    if (!rayFs) QUENCH_SKIP("no ray query shaders in this build");
    const std::array<float, 12> vertices = quad(0.0f);
    Result<Buffer> vb = device.createBuffer({.usage = BufferUsage::Vertex, .size = sizeof(vertices)});
    Result<Buffer> ib = device.createBuffer({.usage = BufferUsage::Index, .size = sizeof(kQuadIndices)});
    Result<Texture> target =
        device.createTexture({.usage = TextureUsage::ColorTarget, .width = kSize, .height = kSize});
    const ColorTargetDesc color{.format = TextureFormat::Rgba8Unorm};
    Result<GraphicsPipeline> pipeline = device.createPipeline(
        {.vertexShader = shaders::render.find("fullscreen_vs"), .fragmentShader = rayFs, .colorTargets = {&color, 1}});
    Result<AccelerationStructure> bottom = device.createAccelerationStructure({.vertexCount = 4, .triangleCount = 2});
    Result<AccelerationStructure> top =
        device.createAccelerationStructure({.level = AccelerationStructureLevel::Top, .instanceCapacity = 4});
    REQUIRE(vb && ib && target && pipeline && bottom && top, "creation failed");
    REQUIRE(device.upload(*vb, 0, std::as_bytes(std::span(vertices))) &&
                device.upload(*ib, 0, std::as_bytes(std::span(kQuadIndices))),
            "upload failed");
    RayScene s{std::move(*vb), std::move(*ib), std::move(*target), std::move(*pipeline)};
    const RayGeometry geometry{.vertices = s.vertices, .vertexCount = 4, .indices = s.indices, .triangleCount = 2};

    const auto build = [&](float rightDepth) {
        const RayInstance instances[] = {
            {.bottomLevel = &*bottom, .transform = translation(-0.5f, 0.0f, 0.0f), .id = 7},
            {.bottomLevel = &*bottom, .transform = translation(0.5f, 0.0f, -rightDepth), .id = 9},
        };
        CommandBuffer commands = device.acquireCommandBuffer();
        AccelerationStructurePass pass = commands.beginAccelerationStructurePass();
        if (rightDepth == 2.0f) pass.build(*bottom, geometry);
        pass.build(*top, instances);
        pass.end();
        return bool(commands.submit());
    };
    REQUIRE(build(2.0f), "build failed");
    std::vector<Rgba8> pixels = trace(device, s, *top);
    REQUIRE(pixels.size() == kSize * kSize, "readback failed");
    const Hit left = hitAt(pixels, 8, 16), right = hitAt(pixels, 24, 16), above = hitAt(pixels, 16, 2);
    std::printf("  left %d id %d at %.2f m, right %d id %d at %.2f m, above %d\n", left.hit, left.id, left.distance,
                right.hit, right.id, right.distance, above.hit);
    CHECK(left.hit && left.id == 7 && std::abs(left.distance - 10.0f) < 0.1f, "left: %d, id %d, %.2f m", left.hit,
          left.id, left.distance);
    CHECK(right.hit && right.id == 9 && std::abs(right.distance - 12.0f) < 0.1f, "right: %d, id %d, %.2f m", right.hit,
          right.id, right.distance);
    CHECK(!above.hit, "a hit above the quads");

    // The top level of the next frame: the right instance moved 2 m further away.
    REQUIRE(build(4.0f), "rebuild failed");
    pixels = trace(device, s, *top);
    REQUIRE(pixels.size() == kSize * kSize, "readback failed");
    const Hit moved = hitAt(pixels, 24, 16);
    CHECK(moved.hit && moved.id == 9 && std::abs(moved.distance - 14.0f) < 0.1f, "moved: %d, id %d, %.2f m", moved.hit,
          moved.id, moved.distance);
    CHECK(hitAt(pixels, 8, 16).id == 7, "left instance lost");
}

// The quad is counter-clockwise seen from +z, where the rays come from (ray_face_fs): front faces of a plain
// instance and of a mirrored one whose normal faces the rays; back faces of a turned and of a mirrored instance
// whose normal faces away.
QUENCH_TEST(ray_query_front_faces) {
    QUENCH_GPU_DEVICE(device);
    if (!device.caps().rayTracing) QUENCH_SKIP("no ray tracing (gpu::Caps::rayTracing)");
    const ShaderBlob* rayFaceFs = shaders::render.find("ray_face_fs");
    if (!rayFaceFs) QUENCH_SKIP("no ray query shaders in this build");
    const std::array<float, 12> vertices = quad(0.0f);
    std::optional<RayScene> s = rayScene(device, vertices, kQuadIndices, rayFaceFs);
    Result<AccelerationStructure> bottom = device.createAccelerationStructure({.vertexCount = 4, .triangleCount = 2});
    Result<AccelerationStructure> top =
        device.createAccelerationStructure({.level = AccelerationStructureLevel::Top, .instanceCapacity = 4});
    REQUIRE(s && bottom && top, "creation failed");

    // 0.4 m wide, side by side at x -0.75, -0.25, 0.25 and 0.75.
    const RayInstance instances[] = {
        {.bottomLevel = &*bottom, .transform = {0.4f, 0, 0, -0.75f, 0, 0.4f, 0, 0, 0, 0, 0.4f, 0}, .id = 1},
        {.bottomLevel = &*bottom, .transform = {-0.4f, 0, 0, -0.25f, 0, 0.4f, 0, 0, 0, 0, -0.4f, 0}, .id = 2},
        {.bottomLevel = &*bottom, .transform = {-0.4f, 0, 0, 0.25f, 0, 0.4f, 0, 0, 0, 0, 0.4f, 0}, .id = 3},
        {.bottomLevel = &*bottom, .transform = {0.4f, 0, 0, 0.75f, 0, 0.4f, 0, 0, 0, 0, -0.4f, 0}, .id = 4},
    };
    {
        CommandBuffer commands = device.acquireCommandBuffer();
        AccelerationStructurePass pass = commands.beginAccelerationStructurePass();
        pass.build(*bottom, {.vertices = s->vertices, .vertexCount = 4, .indices = s->indices, .triangleCount = 2});
        pass.build(*top, instances);
        pass.end();
        REQUIRE(commands.submit(), "build failed");
    }
    const std::vector<Rgba8> pixels = trace(device, *s, *top);
    REQUIRE(pixels.size() == kSize * kSize, "readback failed");
    struct Expected {
        std::uint32_t x;
        int id;
        bool front;
        const char* what;
    };
    for (const Expected& e : {Expected{4, 1, true, "plain"}, Expected{12, 2, false, "turned"},
                              Expected{20, 3, true, "mirrored in x"}, Expected{28, 4, false, "mirrored in z"}}) {
        const Rgba8 p = pixels[16 * kSize + e.x];
        const bool hit = p.r > 127, front = p.g > 127;
        std::printf("  %s: hit %d, id %d, front %d\n", e.what, hit, p.b, front);
        CHECK(hit && p.b == e.id && front == e.front, "%s: hit %d, id %d, front %d (expected %d)", e.what, hit, p.b,
              front, e.front);
    }
}

// A bottom level refitted to moved vertices (skinned meshes): rays see the new positions.
QUENCH_TEST(ray_query_refit) {
    QUENCH_GPU_DEVICE(device);
    if (!device.caps().rayTracing) QUENCH_SKIP("no ray tracing (gpu::Caps::rayTracing)");
    const ShaderBlob* rayFs = shaders::render.find("ray_fs");
    if (!rayFs) QUENCH_SKIP("no ray query shaders in this build");
    // Two vertex sets in one buffer: the quad at z 0, then at z -3 and twice as wide.
    std::array<float, 24> vertices{};
    const std::array<float, 12> near = quad(0.0f), far = quad(-3.0f);
    std::memcpy(vertices.data(), near.data(), sizeof(near));
    std::memcpy(vertices.data() + 12, far.data(), sizeof(far));
    for (int v = 0; v < 4; ++v) vertices[std::size_t(12 + v * 3)] *= 2.0f;
    Result<Buffer> vb = device.createBuffer({.usage = BufferUsage::Vertex, .size = sizeof(vertices)});
    Result<Buffer> ib = device.createBuffer({.usage = BufferUsage::Index, .size = sizeof(kQuadIndices)});
    Result<Texture> target =
        device.createTexture({.usage = TextureUsage::ColorTarget, .width = kSize, .height = kSize});
    const ColorTargetDesc color{.format = TextureFormat::Rgba8Unorm};
    Result<GraphicsPipeline> pipeline = device.createPipeline(
        {.vertexShader = shaders::render.find("fullscreen_vs"), .fragmentShader = rayFs, .colorTargets = {&color, 1}});
    Result<AccelerationStructure> bottom =
        device.createAccelerationStructure({.vertexCount = 4, .triangleCount = 2, .allowRefit = true});
    Result<AccelerationStructure> top =
        device.createAccelerationStructure({.level = AccelerationStructureLevel::Top, .instanceCapacity = 1});
    REQUIRE(vb && ib && target && pipeline && bottom && top, "creation failed");
    REQUIRE(device.upload(*vb, 0, std::as_bytes(std::span(vertices))) &&
                device.upload(*ib, 0, std::as_bytes(std::span(kQuadIndices))),
            "upload failed");
    RayScene s{std::move(*vb), std::move(*ib), std::move(*target), std::move(*pipeline)};
    const RayInstance instance{.bottomLevel = &*bottom, .id = 3};

    const auto update = [&](bool refit) {
        RayGeometry geometry{.vertices = s.vertices, .vertexCount = 4, .indices = s.indices, .triangleCount = 2};
        CommandBuffer commands = device.acquireCommandBuffer();
        AccelerationStructurePass pass = commands.beginAccelerationStructurePass();
        if (refit) {
            geometry.vertexOffset = 12 * sizeof(float);
            pass.refit(*bottom, geometry);
        } else {
            pass.build(*bottom, geometry);
        }
        pass.build(*top, {&instance, 1});
        pass.end();
        return bool(commands.submit());
    };
    REQUIRE(update(false), "build failed");
    std::vector<Rgba8> pixels = trace(device, s, *top);
    REQUIRE(pixels.size() == kSize * kSize, "readback failed");
    const Hit before = hitAt(pixels, 16, 16), outside = hitAt(pixels, 2, 16);
    CHECK(before.hit && before.id == 3 && std::abs(before.distance - 10.0f) < 0.1f, "built: %d, id %d, %.2f m",
          before.hit, before.id, before.distance);
    CHECK(!outside.hit, "a hit outside the quad");

    REQUIRE(update(true), "refit failed");
    pixels = trace(device, s, *top);
    REQUIRE(pixels.size() == kSize * kSize, "readback failed");
    const Hit after = hitAt(pixels, 16, 16), wider = hitAt(pixels, 2, 16);
    std::printf("  built %.2f m, refitted %.2f m, outside %d -> %d\n", before.distance, after.distance, outside.hit,
                wider.hit);
    CHECK(after.hit && std::abs(after.distance - 13.0f) < 0.1f, "refitted: %d, %.2f m", after.hit, after.distance);
    CHECK(wider.hit && std::abs(wider.distance - 13.0f) < 0.1f, "the wider quad: %d, %.2f m", wider.hit,
          wider.distance);
}

// A top level refitted to a moved instance: rays see it where a fresh build puts it. A refit before the first build
// or with another bottom level builds instead, as one of a top level without allowRefit does.
QUENCH_TEST(ray_query_top_level_refit) {
    QUENCH_GPU_DEVICE(device);
    if (!device.caps().rayTracing) QUENCH_SKIP("no ray tracing (gpu::Caps::rayTracing)");
    const ShaderBlob* rayFs = shaders::render.find("ray_fs");
    if (!rayFs) QUENCH_SKIP("no ray query shaders in this build");
    const std::array<float, 12> vertices = quad(0.0f);
    std::optional<RayScene> s = rayScene(device, vertices, kQuadIndices, rayFs);
    Result<AccelerationStructure> first = device.createAccelerationStructure({.vertexCount = 4, .triangleCount = 2});
    Result<AccelerationStructure> second = device.createAccelerationStructure({.vertexCount = 4, .triangleCount = 2});
    Result<AccelerationStructure> top = device.createAccelerationStructure(
        {.level = AccelerationStructureLevel::Top, .instanceCapacity = 2, .allowRefit = true});
    Result<AccelerationStructure> fresh =
        device.createAccelerationStructure({.level = AccelerationStructureLevel::Top, .instanceCapacity = 2});
    REQUIRE(s && first && second && top && fresh, "creation failed");
    {
        const RayGeometry geometry{
            .vertices = s->vertices, .vertexCount = 4, .indices = s->indices, .triangleCount = 2};
        CommandBuffer commands = device.acquireCommandBuffer();
        AccelerationStructurePass pass = commands.beginAccelerationStructurePass();
        pass.build(*first, geometry);
        pass.build(*second, geometry);
        pass.end();
        REQUIRE(commands.submit(), "bottom-level builds failed");
    }
    // `top` refitted, `fresh` built (or refitted without allowRefit) from the same instance.
    const auto update = [&](const RayInstance& instance, bool refitFresh) {
        CommandBuffer commands = device.acquireCommandBuffer();
        AccelerationStructurePass pass = commands.beginAccelerationStructurePass();
        pass.refit(*top, {&instance, 1});
        if (refitFresh)
            pass.refit(*fresh, {&instance, 1});
        else
            pass.build(*fresh, {&instance, 1});
        pass.end();
        return bool(commands.submit());
    };
    const auto check = [&](const char* what, std::uint32_t x, int id, float distance) {
        const std::vector<Rgba8> refitted = trace(device, *s, *top);
        const std::vector<Rgba8> built = trace(device, *s, *fresh);
        REQUIRE(refitted.size() == kSize * kSize && built.size() == kSize * kSize, "readback failed");
        int differing = 0;
        for (std::size_t i = 0; i < refitted.size(); ++i) differing += !test::near(refitted[i], built[i]);
        const Hit at = hitAt(refitted, x, 16), other = hitAt(refitted, kSize - 1 - x, 16);
        std::printf("  %s: id %d at %.2f m, other side %d, %d pixels differ from a build\n", what, at.id, at.distance,
                    other.hit, differing);
        CHECK(at.hit && at.id == id && std::abs(at.distance - distance) < 0.1f, "%s: %d, id %d, %.2f m", what, at.hit,
              at.id, at.distance);
        CHECK(!other.hit && differing == 0, "%s: a hit on the other side %d, %d pixels differ from a build", what,
              other.hit, differing);
    };

    REQUIRE(update({.bottomLevel = &*first, .transform = translation(-0.5f, 0.0f, 0.0f), .id = 5}, false),
            "first update failed");
    check("before a build", 8, 5, 10.0f);
    REQUIRE(update({.bottomLevel = &*first, .transform = translation(0.5f, 0.0f, -2.0f), .id = 6}, false),
            "refit failed");
    check("moved", 24, 6, 12.0f);
    REQUIRE(update({.bottomLevel = &*second, .transform = translation(-0.5f, 0.0f, -1.0f), .id = 8}, true),
            "refit with another bottom level failed");
    check("another bottom level", 8, 8, 11.0f);
}

// A bottom level of a height field (512 triangles) compacted: smaller, and rays see the same hits through it.
QUENCH_TEST(ray_query_compaction) {
    QUENCH_GPU_DEVICE(device);
    if (!device.caps().rayTracing) QUENCH_SKIP("no ray tracing (gpu::Caps::rayTracing)");
    const ShaderBlob* rayFs = shaders::render.find("ray_fs");
    if (!rayFs) QUENCH_SKIP("no ray query shaders in this build");
    constexpr std::uint32_t kCells = 16, kRow = kCells + 1;
    std::vector<float> vertices;
    for (std::uint32_t j = 0; j < kRow; ++j) {
        for (std::uint32_t i = 0; i < kRow; ++i) {
            const float x = -0.75f + 1.5f * float(i) / kCells, y = -0.75f + 1.5f * float(j) / kCells;
            vertices.insert(vertices.end(), {x, y, 0.3f * std::sin(4.0f * x) * std::cos(3.0f * y)});
        }
    }
    std::vector<std::uint32_t> indices;
    for (std::uint32_t j = 0; j < kCells; ++j) {
        for (std::uint32_t i = 0; i < kCells; ++i) {
            const std::uint32_t v = j * kRow + i;
            indices.insert(indices.end(), {v, v + 1, v + kRow + 1, v, v + kRow + 1, v + kRow});
        }
    }
    const std::uint32_t vertexCount = kRow * kRow, triangleCount = kCells * kCells * 2;
    std::optional<RayScene> s = rayScene(device, vertices, indices, rayFs);
    Result<AccelerationStructure> bottom =
        device.createAccelerationStructure({.vertexCount = vertexCount, .triangleCount = triangleCount});
    Result<AccelerationStructure> top =
        device.createAccelerationStructure({.level = AccelerationStructureLevel::Top, .instanceCapacity = 1});
    REQUIRE(s && bottom && top, "creation failed");
    CHECK(!device.compactedSize(*bottom), "a compacted size without a query");

    const auto submitAndWait = [&](CommandBuffer& commands) {
        Result<Fence> fence = commands.submitWithFence();
        if (fence) device.wait(*fence);
        return bool(fence);
    };
    {
        CommandBuffer commands = device.acquireCommandBuffer();
        AccelerationStructurePass pass = commands.beginAccelerationStructurePass();
        pass.build(*bottom, {.vertices = s->vertices,
                             .vertexCount = vertexCount,
                             .indices = s->indices,
                             .triangleCount = triangleCount});
        pass.queryCompactedSize(*bottom);
        const RayInstance instance{.bottomLevel = &*bottom, .id = 2};
        pass.build(*top, {&instance, 1});
        pass.end();
        CHECK(!device.compactedSize(*bottom), "a compacted size before the command buffer was submitted");
        REQUIRE(submitAndWait(commands), "build failed");
    }
    const std::optional<std::uint32_t> size = device.compactedSize(*bottom);
    REQUIRE(size, "no compacted size after the command buffer completed");
    const std::vector<Rgba8> original = trace(device, *s, *top);
    REQUIRE(original.size() == kSize * kSize, "readback failed");

    Result<AccelerationStructure> compacted = device.createAccelerationStructure({.compactedSize = *size});
    REQUIRE(compacted, "creation of the compacted bottom level failed");
    std::printf("  %u triangles: %llu bytes built, %u bytes compacted (%.0f%%), allocated %llu\n", triangleCount,
                static_cast<unsigned long long>(bottom->bytes()), *size, 100.0 * *size / double(bottom->bytes()),
                static_cast<unsigned long long>(compacted->bytes()));
    CHECK(*size > 0 && *size < bottom->bytes(), "compacted %u bytes of %llu", *size,
          static_cast<unsigned long long>(bottom->bytes()));
    CHECK(compacted->bytes() >= *size, "allocated %llu of %u bytes",
          static_cast<unsigned long long>(compacted->bytes()), *size);
    {
        CommandBuffer commands = device.acquireCommandBuffer();
        AccelerationStructurePass pass = commands.beginAccelerationStructurePass();
        pass.copyAndCompact(*bottom, *compacted);
        const RayInstance instance{.bottomLevel = &*compacted, .id = 2};
        pass.build(*top, {&instance, 1});
        pass.end();
        REQUIRE(submitAndWait(commands), "copy failed");
    }
    bottom->reset();
    const std::vector<Rgba8> copy = trace(device, *s, *top);
    REQUIRE(copy.size() == kSize * kSize, "readback failed");
    int differing = 0, hits = 0;
    for (std::size_t i = 0; i < copy.size(); ++i) {
        differing += !test::near(copy[i], original[i]);
        hits += copy[i].r > 127;
    }
    std::printf("  %d of %u pixels hit, %d differ from the original\n", hits, kSize * kSize, differing);
    CHECK(hits > 0 && differing == 0, "%d hits, %d pixels differ from the original", hits, differing);
}

namespace {

float halfToFloat(std::uint16_t h) {
    const int exponent = (h >> 10) & 0x1f, mantissa = h & 0x3ff;
    const float sign = (h & 0x8000) ? -1.0f : 1.0f;
    if (exponent == 0) return sign * std::ldexp(float(mantissa), -24);
    if (exponent == 31) return sign * INFINITY;
    return sign * std::ldexp(float(mantissa | 0x400), exponent - 25);
}

// Pixel x, y of an Rgba16Float texture as floats.
std::array<float, 4> readHalf4(Device& device, const Texture& texture, std::uint32_t x, std::uint32_t y) {
    Result<std::vector<std::byte>> bytes = device.download({.texture = texture});
    if (!bytes) return {-1.0f, -1.0f, -1.0f, -1.0f};
    std::array<std::uint16_t, 4> h{};
    std::memcpy(h.data(), bytes->data() + (std::size_t(y) * texture.desc().width + x) * 8, 8);
    return {halfToFloat(h[0]), halfToFloat(h[1]), halfToFloat(h[2]), halfToFloat(h[3])};
}

} // namespace

// MetalFX spatial and temporal upscaling of a flat color: the output keeps it (gpu::Caps::*Upscaling), also with
// an exposure for the temporal one.
QUENCH_TEST(upscale_flat_color) {
    QUENCH_GPU_DEVICE(device);
    const Caps& caps = device.caps();
    if (!caps.spatialUpscaling && !caps.temporalUpscaling) QUENCH_SKIP("no upscaling on this device");
    const TextureUsage sampledTarget = TextureUsage::ColorTarget | TextureUsage::Sampled;
    Result<Texture> color =
        device.createTexture({.format = TextureFormat::Rgba16Float, .usage = sampledTarget, .width = 32, .height = 32});
    Result<Texture> depth = device.createTexture({.format = TextureFormat::Depth32Float,
                                                  .usage = TextureUsage::DepthStencilTarget | TextureUsage::Sampled,
                                                  .width = 32,
                                                  .height = 32});
    Result<Texture> motion =
        device.createTexture({.format = TextureFormat::Rg16Float, .usage = sampledTarget, .width = 32, .height = 32});
    REQUIRE(color && depth && motion, "creation failed");
    {
        CommandBuffer commands = device.acquireCommandBuffer();
        const DepthTarget dt{.texture = *depth, .store = StoreOp::Store, .clearDepth = 0.5f};
        commands.beginRenderPass(ColorTarget{.texture = *color, .clear = {0.5f, 0.25f, 2.0f, 1.0f}}, &dt).end();
        commands.beginRenderPass(ColorTarget{.texture = *motion, .clear = {0.0f, 0.0f, 0.0f, 0.0f}}).end();
        REQUIRE(commands.submit(), "clear failed");
    }
    for (const UpscalerType type : {UpscalerType::Spatial, UpscalerType::Temporal}) {
        const bool temporal = type == UpscalerType::Temporal;
        if (!(temporal ? caps.temporalUpscaling : caps.spatialUpscaling)) continue;
        Result<Upscaler> upscaler = device.createUpscaler(
            {.type = type, .inputWidth = 32, .inputHeight = 32, .outputWidth = 64, .outputHeight = 64});
        Result<Texture> output = device.createTexture({.format = TextureFormat::Rgba16Float,
                                                       .usage = TextureUsage::Sampled | TextureUsage::ShaderWrite,
                                                       .width = 64,
                                                       .height = 64});
        REQUIRE(upscaler && output, "%s upscaler: %s", temporal ? "temporal" : "spatial",
                upscaler ? output.error().c_str() : upscaler.error().c_str());
        // A few frames, as a game runs it (the temporal one blends its history); the last one timed.
        for (int frame = 0; frame < 3; ++frame) {
            const bool timed = frame == 2;
            device.setPassTiming(timed);
            CommandBuffer commands = device.acquireCommandBuffer();
            UpscaleDesc desc{.color = *color, .output = *output};
            if (temporal) {
                desc.depth = *depth;
                desc.motion = *motion;
                desc.exposure = 2.0f;
                desc.reset = frame == 0;
            }
            commands.beginTiming("upscale");
            commands.upscale(*upscaler, desc);
            commands.endTiming();
            Result<Fence> fence = commands.submitWithFence();
            REQUIRE(fence, "submit failed: %s", fence.error().c_str());
            if (!timed || !caps.gpuPassTiming) continue;
            device.wait(*fence);
            const std::vector<GpuTiming> timings = device.gpuTimings(*fence);
            const std::optional<double> ms = device.gpuMilliseconds(*fence);
            REQUIRE(timings.size() == 1 && ms, "%zu ranges", timings.size());
            const GpuTiming& t = timings[0];
            std::printf("  %s timed: %.4f ms busy, %.4f .. %.4f ms, command buffer %.4f ms\n",
                        temporal ? "temporal" : "spatial", t.milliseconds, t.startMilliseconds, t.endMilliseconds, *ms);
            CHECK(t.name == "upscale" && t.milliseconds > 0.0 && t.endMilliseconds <= *ms * 1.05 + 0.01,
                  "'%s': %.4f ms busy, ends at %.4f ms, command buffer %.4f ms", t.name.c_str(), t.milliseconds,
                  t.endMilliseconds, *ms);
        }
        device.setPassTiming(false);
        const std::array<float, 4> c = readHalf4(device, *output, 32, 32);
        std::printf("  %s: %.3f %.3f %.3f\n", temporal ? "temporal" : "spatial", c[0], c[1], c[2]);
        CHECK(std::abs(c[0] - 0.5f) < 0.05f && std::abs(c[1] - 0.25f) < 0.03f && std::abs(c[2] - 2.0f) < 0.2f,
              "%s: %.3f %.3f %.3f", temporal ? "temporal" : "spatial", c[0], c[1], c[2]);
    }
}

// MetalFX's temporal denoised upscaling of a flat lit floor seen from above: the output keeps its color
// (gpu::Caps::denoisedUpscaling).
QUENCH_TEST(upscale_denoised_flat_color) {
    QUENCH_GPU_DEVICE(device);
    if (!device.caps().denoisedUpscaling) QUENCH_SKIP("no denoised upscaling (gpu::Caps::denoisedUpscaling)");
    constexpr std::uint32_t kIn = 64, kOut = 128;
    const TextureUsage sampledTarget = TextureUsage::ColorTarget | TextureUsage::Sampled;
    const auto input = [&](TextureFormat format) {
        return device.createTexture({.format = format, .usage = sampledTarget, .width = kIn, .height = kIn});
    };
    Result<Texture> color = input(TextureFormat::Rgba16Float), motion = input(TextureFormat::Rg16Float);
    Result<Texture> diffuse = input(TextureFormat::Rgba8Unorm), specular = input(TextureFormat::Rgba8Unorm);
    Result<Texture> normal = input(TextureFormat::Rgba16Float), roughness = input(TextureFormat::R16Float);
    Result<Texture> depth = device.createTexture({.format = TextureFormat::Depth32Float,
                                                  .usage = TextureUsage::DepthStencilTarget | TextureUsage::Sampled,
                                                  .width = kIn,
                                                  .height = kIn});
    Result<Texture> output = device.createTexture({.format = TextureFormat::Rgba16Float,
                                                   .usage = TextureUsage::Sampled | TextureUsage::ShaderWrite,
                                                   .width = kOut,
                                                   .height = kOut});
    Result<Upscaler> upscaler = device.createUpscaler({.type = UpscalerType::TemporalDenoised,
                                                       .inputWidth = kIn,
                                                       .inputHeight = kIn,
                                                       .outputWidth = kOut,
                                                       .outputHeight = kOut});
    REQUIRE(color && motion && diffuse && specular && normal && roughness && depth && output, "creation failed");
    REQUIRE(upscaler, "denoised upscaler: %s", upscaler.error().c_str());

    // The camera 2 m above the floor, looking down; a reversed-depth infinite perspective (90 degrees, near 0.1 m),
    // so the floor is at depth 0.1 / 2.
    constexpr float kNear = 0.1f, kHeight = 2.0f;
    const std::array<float, 16> worldToView = {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 0, 0, -kHeight, 1};
    const std::array<float, 16> viewToClip = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, -1, 0, 0, kNear, 0};
    {
        CommandBuffer commands = device.acquireCommandBuffer();
        const DepthTarget dt{.texture = *depth, .store = StoreOp::Store, .clearDepth = kNear / kHeight};
        commands.beginRenderPass(ColorTarget{.texture = *color, .clear = {0.5f, 0.25f, 2.0f, 1.0f}}, &dt).end();
        commands.beginRenderPass(ColorTarget{.texture = *motion, .clear = {0.0f, 0.0f, 0.0f, 0.0f}}).end();
        commands.beginRenderPass(ColorTarget{.texture = *diffuse, .clear = {0.5f, 0.5f, 0.5f, 1.0f}}).end();
        commands.beginRenderPass(ColorTarget{.texture = *specular, .clear = {0.04f, 0.04f, 0.04f, 1.0f}}).end();
        commands.beginRenderPass(ColorTarget{.texture = *normal, .clear = {0.0f, 1.0f, 0.0f, 0.0f}}).end();
        commands.beginRenderPass(ColorTarget{.texture = *roughness, .clear = {0.5f, 0.0f, 0.0f, 0.0f}}).end();
        REQUIRE(commands.submit(), "clear failed");
    }
    for (int frame = 0; frame < 4; ++frame) {
        CommandBuffer commands = device.acquireCommandBuffer();
        commands.upscale(*upscaler, {.color = *color,
                                     .depth = *depth,
                                     .motion = *motion,
                                     .output = *output,
                                     .diffuseAlbedo = *diffuse,
                                     .specularAlbedo = *specular,
                                     .normal = *normal,
                                     .roughness = *roughness,
                                     .worldToView = worldToView,
                                     .viewToClip = viewToClip,
                                     .reset = frame == 0});
        REQUIRE(commands.submit(), "submit failed");
    }
    const std::array<float, 4> center = readHalf4(device, *output, kOut / 2, kOut / 2);
    const std::array<float, 4> corner = readHalf4(device, *output, 2, 2);
    std::printf("  denoised: center %.3f %.3f %.3f, corner %.3f %.3f %.3f\n", center[0], center[1], center[2],
                corner[0], corner[1], corner[2]);
    for (const std::array<float, 4>& c : {center, corner})
        CHECK(std::abs(c[0] - 0.5f) < 0.05f && std::abs(c[1] - 0.25f) < 0.03f && std::abs(c[2] - 2.0f) < 0.2f,
              "denoised: %.3f %.3f %.3f", c[0], c[1], c[2]);
}
