#include "GpuTest.h"

#include "core/Platform.h"
#include "gpu/Backend.h"
#include "render_shaders.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <optional>
#include <thread>
#include <vector>

using namespace quench;
using namespace quench::gpu;
using test::Rgba8;

namespace {

std::vector<std::byte> pattern(std::size_t size, unsigned seed) {
    std::vector<std::byte> bytes(size);
    for (std::size_t i = 0; i < size; ++i) bytes[i] = std::byte((i * 7 + seed) & 0xff);
    return bytes;
}

std::span<const std::byte> asBytes(const std::vector<Rgba8>& pixels) { return std::as_bytes(std::span(pixels)); }

} // namespace

QUENCH_TEST(format_info) {
    CHECK(formatInfo(TextureFormat::Rgba8Unorm).blockBytes == 4, "Rgba8Unorm");
    CHECK(levelByteSize(TextureFormat::Rgba8Unorm, 5, 3) == 60, "Rgba8Unorm 5 x 3");
    CHECK(levelByteSize(TextureFormat::Rgba16Float, 4, 4, 6) == 768, "Rgba16Float 4 x 4 x 6");
    // Block formats round up to whole 4 x 4 blocks.
    CHECK(levelByteSize(TextureFormat::Bc7RgbaUnorm, 5, 5) == 64, "Bc7 5 x 5");
    CHECK(levelByteSize(TextureFormat::Bc1RgbaUnorm, 1, 1) == 8, "Bc1 1 x 1");
    CHECK(levelByteSize(TextureFormat::Astc4x4Unorm, 8, 4) == 32, "Astc4x4 8 x 4");
    CHECK(levelByteSize(TextureFormat::Etc2Rgb8Unorm, 8, 4) == 16 &&
              levelByteSize(TextureFormat::Etc2Rgba8Unorm, 8, 4) == 32,
          "Etc2 8 x 4");
    CHECK(formatInfo(TextureFormat::Depth32FloatStencil8).depth &&
              formatInfo(TextureFormat::Depth32FloatStencil8).stencil,
          "Depth32FloatStencil8");
    CHECK(formatInfo(TextureFormat::Rgba8UnormSrgb).srgb && !formatInfo(TextureFormat::Rgba8Unorm).srgb, "sRGB flags");
    CHECK(fullMipCount(1, 1) == 1 && fullMipCount(256, 64) == 9 && fullMipCount(5, 3) == 3, "fullMipCount");
}

QUENCH_TEST(caps) {
    QUENCH_GPU_DEVICE(device);
    const Caps& caps = device.caps();
    std::printf("  backend %s, driver %s, device '%s', shaders %s, gpuTiming %d, gpuPassTiming %d, depthClamp %d, "
                "depthBiasClamp %d, indirectDraw %d, compute %d, BC %d, ASTC %d, ETC2 %d\n",
                backendName(caps.backend), caps.driver.c_str(), caps.deviceName.c_str(),
                shaderFormatName(caps.shaderFormat), caps.gpuTiming, caps.gpuPassTiming, caps.depthClamp,
                caps.depthBiasClamp, caps.indirectDraw, caps.computeShaders, caps.bcTextures, caps.astcTextures,
                caps.etc2Textures);
    CHECK(caps.backend != Backend::Default, "the device reports the default backend");
    CHECK(caps.computeShaders, "no compute shaders");
    if (caps.backend == Backend::SdlGpu) CHECK(!caps.etc2Textures, "ETC2 on SDL GPU");
    // SDL GPU has no timestamps inside a command buffer: the engine writes its own on Direct3D 12, in builds with ray
    // queries. Apple silicon Macs sample them at pass boundaries.
    if (caps.backend == Backend::SdlGpu && caps.driver != "direct3d12")
        CHECK(!caps.gpuPassTiming, "SDL GPU with pass timing");
    if (caps.backend == Backend::Metal && QUENCH_PLATFORM_MACOS) CHECK(caps.gpuPassTiming, "no pass timing");
    if (caps.driver == "metal") {
        CHECK(caps.shaderFormat == (QUENCH_TEST_METALLIB ? ShaderFormat::Metallib : ShaderFormat::Msl), "shaders %s",
              shaderFormatName(caps.shaderFormat));
        CHECK(caps.gpuTiming, "Metal without GPU timing");
        CHECK(caps.depthBiasClamp, "Metal without depth bias clamp");
        // The Simulator's Metal device has no depth clip mode and no indirect draws.
        CHECK(caps.depthClamp == !QUENCH_PLATFORM_IOS_SIMULATOR, "depthClamp %d", caps.depthClamp);
        CHECK(caps.indirectDraw == !QUENCH_PLATFORM_IOS_SIMULATOR, "indirectDraw %d", caps.indirectDraw);
    } else if (caps.driver == "vulkan") {
        CHECK(caps.shaderFormat == ShaderFormat::Spirv, "shaders %s", shaderFormatName(caps.shaderFormat));
        CHECK(!caps.gpuTiming && !caps.depthBiasClamp, "Vulkan: gpuTiming %d, depthBiasClamp %d", caps.gpuTiming,
              caps.depthBiasClamp);
        CHECK(caps.indirectDraw, "Vulkan without indirect draws");
    }
    CHECK(device.supportsFormat(TextureFormat::Rgba8Unorm, TextureType::Texture2D,
                                TextureUsage::Sampled | TextureUsage::ColorTarget),
          "Rgba8Unorm render target");
    CHECK(device.supportsFormat(TextureFormat::Depth32Float, TextureType::Texture2D,
                                TextureUsage::Sampled | TextureUsage::DepthStencilTarget),
          "Depth32Float depth target");
    CHECK(device.supportsSampleCount(TextureFormat::Rgba8Unorm, 4), "4x MSAA");
    CHECK(!device.supportsSampleCount(TextureFormat::Rgba8Unorm, 3), "3 samples");
}

// Backend::Default stands for the platform's backend: the native Metal backend on Apple platforms, else SDL GPU.
QUENCH_TEST(default_backend) {
    CHECK(defaultBackend() == (QUENCH_PLATFORM_APPLE ? Backend::Metal : Backend::SdlGpu), "default backend %s",
          backendName(defaultBackend()));
    CHECK(backendAvailable(defaultBackend()) && backendAvailable(Backend::SdlGpu), "backends not available");
}

// A native Metal device that cannot start gives an SDL GPU device (with a warning), not an error.
QUENCH_TEST(native_fallback) {
    if (!QUENCH_PLATFORM_APPLE) QUENCH_SKIP("no native Metal backend on this platform");
    QUENCH_GPU_DEVICE(device);
    gpu::detail::setNativeDeviceFailsForTesting(true);
    Result<Device> fallback = Device::create({.debug = true, .backend = Backend::Metal});
    gpu::detail::setNativeDeviceFailsForTesting(false);
    REQUIRE(fallback, "no device after the fallback: %s", fallback.error().c_str());
    CHECK(fallback->caps().backend == Backend::SdlGpu, "backend %s", backendName(fallback->caps().backend));
    CHECK(fallback->caps().driver == device.caps().driver, "driver %s, the other device's %s",
          fallback->caps().driver.c_str(), device.caps().driver.c_str());
    Result<Buffer> buffer = fallback->createBuffer({.size = 16});
    CHECK(buffer, "a buffer on the fallback device: %s", buffer ? "" : buffer.error().c_str());
}

QUENCH_TEST(live_resources) {
    QUENCH_GPU_DEVICE(device);
    REQUIRE(device.liveResources() == 0, "%lld at start", static_cast<long long>(device.liveResources()));
    Result<Texture> texture = device.createTexture({.width = 4, .height = 4, .name = "live texture"});
    Result<Buffer> buffer = device.createBuffer({.size = 64, .name = "live buffer"});
    Result<Sampler> sampler = device.createSampler({});
    Result<TransferBuffer> transfer = device.createTransferBuffer({.size = 64});
    REQUIRE(texture && buffer && sampler && transfer, "creation failed");
    CHECK(device.liveResources() == 4, "%lld live", static_cast<long long>(device.liveResources()));
    CHECK(texture->desc().width == 4 && texture->desc().name.empty(), "desc kept without the name");

    Texture moved = std::move(texture).value();
    CHECK(device.liveResources() == 4, "%lld live after a move", static_cast<long long>(device.liveResources()));
    moved.reset();
    buffer->reset();
    sampler->reset();
    transfer->reset();
    CHECK(device.liveResources() == 0, "%lld live after release", static_cast<long long>(device.liveResources()));
}

// Assigning a device destroys the previous one the way its destructor does.
QUENCH_TEST(device_move) {
    QUENCH_GPU_DEVICE(device);
    std::optional<Device> other = test::createGpuDevice();
    REQUIRE(other, "second device");
    Result<Buffer> buffer = other->createBuffer({.size = 16});
    REQUIRE(buffer, "%s", buffer.error().c_str());
    buffer->reset();
    device = std::move(*other);
    CHECK(device.liveResources() == 0, "%lld live", static_cast<long long>(device.liveResources()));
    Result<Buffer> again = device.createBuffer({.size = 16});
    CHECK(again, "create on the moved device: %s", again ? "" : again.error().c_str());
}

// An unsupported combination is an error the caller can handle (a fallback), not a crash.
QUENCH_TEST(unsupported_texture_fails) {
    QUENCH_GPU_DEVICE(device);
    Result<Texture> texture = device.createTexture(
        {.format = TextureFormat::Bc7RgbaUnorm, .usage = TextureUsage::ColorTarget, .width = 4, .height = 4});
    CHECK(!texture, "a BC7 render target was created");
    if (!texture) std::printf("  expected error: %s\n", texture.error().c_str());
    CHECK(device.liveResources() == 0, "%lld live", static_cast<long long>(device.liveResources()));
}

QUENCH_TEST(buffer_round_trip) {
    QUENCH_GPU_DEVICE(device);
    Result<Buffer> buffer = device.createBuffer({.usage = BufferUsage::Vertex, .size = 256, .name = "round trip"});
    REQUIRE(buffer, "%s", buffer.error().c_str());
    const std::vector<std::byte> data = pattern(256, 3);
    Result<void> up = device.upload(*buffer, 0, data);
    REQUIRE(up, "upload: %s", up.error().c_str());
    Result<std::vector<std::byte>> all = device.download(*buffer, 0, 256);
    REQUIRE(all, "download: %s", all.error().c_str());
    CHECK(*all == data, "contents differ");

    const std::vector<std::byte> patch = pattern(16, 100);
    up = device.upload(*buffer, 64, patch);
    REQUIRE(up, "upload at 64: %s", up.error().c_str());
    Result<std::vector<std::byte>> part = device.download(*buffer, 60, 24);
    REQUIRE(part && part->size() == 24, "partial download");
    CHECK(std::memcmp(part->data(), data.data() + 60, 4) == 0, "bytes before the patch changed");
    CHECK(std::memcmp(part->data() + 4, patch.data(), 16) == 0, "patch missing");
    CHECK(std::memcmp(part->data() + 20, data.data() + 80, 4) == 0, "bytes after the patch changed");
}

QUENCH_TEST(texture_round_trip) {
    QUENCH_GPU_DEVICE(device);
    // An odd width: rows are tightly packed in both directions.
    Result<Texture> texture = device.createTexture({.width = 5, .height = 3, .name = "round trip"});
    REQUIRE(texture, "%s", texture.error().c_str());
    std::vector<Rgba8> pixels(15);
    for (std::uint8_t i = 0; i < 15; ++i) pixels[i] = {i, std::uint8_t(i * 16), std::uint8_t(255 - i), 255};
    Result<void> up = device.upload({.texture = *texture}, asBytes(pixels));
    REQUIRE(up, "upload: %s", up.error().c_str());

    // A sub-region: 2 x 1 texels at (1, 2).
    const std::array<Rgba8, 2> patch{{{1, 2, 3, 4}, {5, 6, 7, 8}}};
    up = device.upload({.texture = *texture, .x = 1, .y = 2, .width = 2, .height = 1}, std::as_bytes(std::span(patch)));
    REQUIRE(up, "region upload: %s", up.error().c_str());
    pixels[2 * 5 + 1] = patch[0];
    pixels[2 * 5 + 2] = patch[1];

    Result<std::vector<std::byte>> back = device.download({.texture = *texture});
    REQUIRE(back && back->size() == 60, "download");
    CHECK(std::memcmp(back->data(), pixels.data(), 60) == 0, "contents differ");

    Result<std::vector<std::byte>> region =
        device.download({.texture = *texture, .x = 1, .y = 2, .width = 2, .height = 1});
    REQUIRE(region && region->size() == 8, "region download");
    CHECK(std::memcmp(region->data(), patch.data(), 8) == 0, "region differs");
}

QUENCH_TEST(texture_array_layers) {
    QUENCH_GPU_DEVICE(device);
    Result<Texture> texture =
        device.createTexture({.type = TextureType::Texture2DArray, .width = 2, .height = 2, .layers = 3});
    REQUIRE(texture, "%s", texture.error().c_str());
    for (std::uint32_t layer = 0; layer < 3; ++layer) {
        const std::vector<Rgba8> pixels(4, Rgba8{std::uint8_t(10 * layer), 0, 0, 255});
        Result<void> up = device.upload({.texture = *texture, .layer = layer}, asBytes(pixels));
        REQUIRE(up, "upload layer %u: %s", layer, up.error().c_str());
    }
    for (std::uint32_t layer = 0; layer < 3; ++layer) {
        Result<std::vector<std::byte>> back = device.download({.texture = *texture, .layer = layer});
        REQUIRE(back && back->size() == 16, "download layer %u", layer);
        CHECK(std::to_integer<int>((*back)[0]) == int(10 * layer), "layer %u holds %d", layer,
              std::to_integer<int>((*back)[0]));
    }
}

// Transfer buffers and copy passes by hand: buffer to buffer, texture to texture, then both read back.
QUENCH_TEST(copy_pass) {
    QUENCH_GPU_DEVICE(device);
    Result<TransferBuffer> staging = device.createTransferBuffer({.size = 64 + 16 * 4});
    Result<Buffer> a = device.createBuffer({.size = 64});
    Result<Buffer> b = device.createBuffer({.size = 64});
    Result<Texture> src = device.createTexture({.width = 4, .height = 4});
    Result<Texture> dst = device.createTexture({.width = 4, .height = 4});
    REQUIRE(staging && a && b && src && dst, "creation failed");

    const std::vector<std::byte> bytes = pattern(64, 9);
    std::vector<Rgba8> texels(16);
    for (std::uint8_t i = 0; i < 16; ++i) texels[i] = {i, i, i, 255};
    std::span<std::byte> mapped = staging->map();
    REQUIRE(mapped.size() == 128, "mapped %zu bytes", mapped.size());
    std::memcpy(mapped.data(), bytes.data(), 64);
    std::memcpy(mapped.data() + 64, texels.data(), 64);
    staging->unmap();

    CommandBuffer commands = device.acquireCommandBuffer();
    REQUIRE(commands, "no command buffer");
    {
        CopyPass copy = commands.beginCopyPass();
        copy.upload(*staging, 0, *a, 0, 64);
        copy.upload(*staging, 64, TextureRegion{.texture = *src});
        copy.copy(*a, 16, *b, 0, 32);
        // The top-right 2 x 2 texels of src to the bottom-left of dst.
        copy.copy(TextureRegion{.texture = *src, .x = 2, .y = 0, .width = 2, .height = 2},
                  TextureRegion{.texture = *dst, .x = 0, .y = 2});
    }
    Result<void> submitted = commands.submit();
    REQUIRE(submitted, "submit: %s", submitted.error().c_str());

    Result<std::vector<std::byte>> bb = device.download(*b, 0, 32);
    REQUIRE(bb, "download b");
    CHECK(std::memcmp(bb->data(), bytes.data() + 16, 32) == 0, "buffer copy differs");
    Result<std::vector<std::byte>> region = device.download({.texture = *dst, .x = 0, .y = 2, .width = 2, .height = 2});
    REQUIRE(region && region->size() == 16, "download dst");
    const Rgba8* got = reinterpret_cast<const Rgba8*>(region->data());
    CHECK(got[0].r == 2 && got[1].r == 3 && got[2].r == 6 && got[3].r == 7, "texture copy: %d %d %d %d", got[0].r,
          got[1].r, got[2].r, got[3].r);
}

// Writes with cycle while earlier work may still read the buffer: what was recorded before a write reads the old
// contents, what was recorded after it the new, over more frames than are in flight and with two writes in one
// command buffer; a command buffer acquired before the one that writes, submitted after it, reads the new.
QUENCH_TEST(buffer_cycle) {
    QUENCH_GPU_DEVICE(device);
    constexpr std::uint32_t kRounds = 6;
    constexpr std::uint32_t kCopies = 2 * kRounds + 1;
    Result<TransferBuffer> staging = device.createTransferBuffer({.size = 128});
    Result<Buffer> buffer = device.createBuffer({.size = 64, .name = "cycled"});
    Result<Buffer> copies = device.createBuffer({.size = 64 * kCopies, .name = "cycle copies"});
    REQUIRE(staging && buffer && copies, "creation failed");
    const auto write = [&](unsigned first) {
        std::span<std::byte> mapped = staging->map(true);
        std::memcpy(mapped.data(), pattern(64, first).data(), 64);
        std::memcpy(mapped.data() + 64, pattern(64, first + 1).data(), 64);
        staging->unmap();
    };
    for (std::uint32_t round = 0; round < kRounds; ++round) {
        write(2 * round);
        CommandBuffer commands = device.acquireCommandBuffer();
        REQUIRE(commands, "no command buffer");
        // A pass per step: one pass would rely on the order of its copies.
        for (std::uint32_t half = 0; half < 2; ++half) {
            commands.beginCopyPass().upload(*staging, half * 64, *buffer, 0, 64, true);
            commands.beginCopyPass().copy(*buffer, 0, *copies, (2 * round + half) * 64, 64);
        }
        Result<void> submitted = commands.submit();
        REQUIRE(submitted, "submit %u: %s", round, submitted.error().c_str());
    }
    write(2 * kRounds);
    CommandBuffer reader = device.acquireCommandBuffer();
    CommandBuffer writer = device.acquireCommandBuffer();
    REQUIRE(reader && writer, "no command buffers");
    {
        CopyPass copy = writer.beginCopyPass();
        copy.upload(*staging, 0, *buffer, 0, 64, true);
    }
    REQUIRE(writer.submit(), "submit the writer");
    {
        CopyPass copy = reader.beginCopyPass();
        copy.copy(*buffer, 0, *copies, (kCopies - 1) * 64, 64);
    }
    REQUIRE(reader.submit(), "submit the reader");

    Result<std::vector<std::byte>> back = device.download(*copies, 0, 64 * kCopies);
    REQUIRE(back && back->size() == 64 * kCopies, "download");
    for (std::uint32_t i = 0; i < kCopies; ++i)
        CHECK(std::memcmp(back->data() + i * 64, pattern(64, i).data(), 64) == 0, "copy %u differs", i);
}

QUENCH_TEST(generate_mipmaps) {
    QUENCH_GPU_DEVICE(device);
    Result<Texture> texture = device.createTexture({.usage = TextureUsage::Sampled | TextureUsage::ColorTarget,
                                                    .width = 4,
                                                    .height = 4,
                                                    .mipLevels = fullMipCount(4, 4),
                                                    .name = "mips"});
    REQUIRE(texture, "%s", texture.error().c_str());
    // Left half white, right half black.
    std::vector<Rgba8> pixels(16);
    for (int i = 0; i < 16; ++i) pixels[i] = (i % 4) < 2 ? Rgba8{255, 255, 255, 255} : Rgba8{0, 0, 0, 255};
    Result<void> up = device.upload({.texture = *texture}, asBytes(pixels));
    REQUIRE(up, "upload: %s", up.error().c_str());

    CommandBuffer commands = device.acquireCommandBuffer();
    commands.generateMipmaps(*texture);
    REQUIRE(commands.submit(), "submit");

    Result<std::vector<std::byte>> level1 = device.download({.texture = *texture, .mipLevel = 1});
    Result<std::vector<std::byte>> level2 = device.download({.texture = *texture, .mipLevel = 2});
    REQUIRE(level1 && level1->size() == 16 && level2 && level2->size() == 4, "downloads");
    const Rgba8* l1 = reinterpret_cast<const Rgba8*>(level1->data());
    const Rgba8 l2 = *reinterpret_cast<const Rgba8*>(level2->data());
    CHECK(l1[0].r == 255 && l1[2].r == 255 && l1[1].r == 0 && l1[3].r == 0, "level 1: %d %d / %d %d", l1[0].r, l1[1].r,
          l1[2].r, l1[3].r);
    CHECK(l2.r >= 126 && l2.r <= 129 && l2.a == 255, "level 2: %d alpha %d", l2.r, l2.a);

    // Non-square: 8 x 2, the last levels 2 x 1 and 1 x 1 (SDL's Vulkan driver blits them to empty regions).
    Result<Texture> wide = device.createTexture({.usage = TextureUsage::Sampled | TextureUsage::ColorTarget,
                                                 .width = 8,
                                                 .height = 2,
                                                 .mipLevels = fullMipCount(8, 2),
                                                 .name = "wide mips"});
    REQUIRE(wide && wide->desc().mipLevels == 4, "wide texture");
    std::vector<Rgba8> widePixels(16, Rgba8{200, 100, 50, 255});
    REQUIRE(device.upload({.texture = *wide}, asBytes(widePixels)), "upload wide");
    commands = device.acquireCommandBuffer();
    commands.generateMipmaps(*wide);
    REQUIRE(commands.submit(), "submit wide");
    Result<std::vector<std::byte>> last = device.download({.texture = *wide, .mipLevel = 3});
    REQUIRE(last && last->size() == 4, "download level 3");
    const Rgba8 l3 = *reinterpret_cast<const Rgba8*>(last->data());
    CHECK(std::abs(l3.r - 200) <= 2 && std::abs(l3.g - 100) <= 2 && l3.a == 255, "wide level 3: %d %d %d %d", l3.r,
          l3.g, l3.b, l3.a);
}

QUENCH_TEST(blit_nearest) {
    QUENCH_GPU_DEVICE(device);
    const TextureUsage usage = TextureUsage::Sampled | TextureUsage::ColorTarget;
    Result<Texture> small = device.createTexture({.usage = usage, .width = 2, .height = 2});
    Result<Texture> large = device.createTexture({.usage = usage, .width = 4, .height = 4});
    REQUIRE(small && large, "creation failed");
    const std::vector<Rgba8> pixels{{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 255, 255}};
    REQUIRE(device.upload({.texture = *small}, asBytes(pixels)), "upload");

    CommandBuffer commands = device.acquireCommandBuffer();
    commands.blit({.source = {.texture = *small}, .destination = {.texture = *large}, .filter = Filter::Nearest});
    REQUIRE(commands.submit(), "submit");

    const std::vector<Rgba8> out = test::readRgba8(device, *large);
    REQUIRE(out.size() == 16, "%zu pixels", out.size());
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            const Rgba8 expected = pixels[(y / 2) * 2 + x / 2];
            CHECK(test::near(out[y * 4 + x], expected, 0), "(%d, %d): %d %d %d", x, y, out[y * 4 + x].r,
                  out[y * 4 + x].g, out[y * 4 + x].b);
        }
}

// Device::setCompileRunner: every pipeline's compile goes through the runner, here to another thread while the asking
// one draws frames with pipelines of its own, which compile in place.
QUENCH_TEST(compile_runner) {
    QUENCH_GPU_DEVICE(device);
    const ColorTargetDesc color{.format = TextureFormat::Rgba8Unorm};
    const GraphicsPipelineDesc desc{.vertexShader = shaders::render.find("fullscreen_vs"),
                                    .fragmentShader = shaders::render.find("uniform_fs"),
                                    .colorTargets = {&color, 1}};
    Result<Texture> target = device.createTexture({.usage = TextureUsage::ColorTarget, .width = 4, .height = 4});
    REQUIRE(target, "texture");
    const auto draws = [&](const GraphicsPipeline& pipeline, Color c) {
        CommandBuffer commands = device.acquireCommandBuffer();
        {
            RenderPass pass = commands.beginRenderPass(ColorTarget{.texture = *target});
            pass.bindPipeline(pipeline);
            pass.pushUniforms(ShaderStage::Fragment, 0, c);
            pass.draw(3);
        }
        if (!commands.submit()) return false;
        const std::vector<Rgba8> out = test::readRgba8(device, *target);
        const auto byte = [](float v) { return std::uint8_t(v * 255.f + .5f); };
        return out.size() == 16 && test::near(out[5], {byte(c.r), byte(c.g), byte(c.b), byte(c.a)});
    };

    const std::thread::id here = std::this_thread::get_id();
    int asked = 0, elsewhere = 0, frames = 0;
    device.setCompileRunner([&](const std::function<void()>& compile) {
        ++asked;
        std::thread::id where = here;
        std::thread worker([&] {
            where = std::this_thread::get_id();
            compile();
        });
        Result<GraphicsPipeline> cover = device.createPipeline(desc);
        if (cover && draws(*cover, {0, 0, 1, 1})) ++frames;
        worker.join();
        if (where != here) ++elsewhere;
    });
    Result<GraphicsPipeline> graphics = device.createPipeline(desc);
    REQUIRE(graphics, "graphics: %s", graphics.error().c_str());
    Result<ComputePipeline> compute = device.createComputePipeline({.shader = shaders::render.find("scale_cs")});
    REQUIRE(compute, "compute: %s", compute.error().c_str());
    CHECK(asked == 2 && elsewhere == 2 && frames == 2, "%d compiles, %d on a worker, %d frames meanwhile", asked,
          elsewhere, frames);
    CHECK(draws(*graphics, {1, 0, 0, 1}), "the pipeline compiled on a worker does not draw");

    // A runner that never runs the compile makes an error, not a pipeline without a body.
    device.setCompileRunner([](const std::function<void()>&) {});
    CHECK(!device.createPipeline(desc), "a pipeline that nobody compiled");

    device.setCompileRunner({});
    Result<GraphicsPipeline> plain = device.createPipeline(desc);
    CHECK(plain && asked == 2 && draws(*plain, {0, 1, 0, 1}), "in place again: %d compiles through the runner", asked);
}

QUENCH_TEST(gpu_timing) {
    QUENCH_GPU_DEVICE(device);
    Result<Texture> target = device.createTexture({.usage = TextureUsage::ColorTarget, .width = 512, .height = 512});
    const ColorTargetDesc color{.format = TextureFormat::Rgba8Unorm};
    Result<GraphicsPipeline> pipeline = device.createPipeline({.vertexShader = shaders::render.find("fullscreen_vs"),
                                                               .fragmentShader = shaders::render.find("uniform_fs"),
                                                               .colorTargets = {&color, 1}});
    REQUIRE(target && pipeline, "creation failed");

    CommandBuffer commands = device.acquireCommandBuffer();
    {
        RenderPass pass = commands.beginRenderPass(ColorTarget{.texture = *target});
        pass.bindPipeline(*pipeline);
        pass.pushUniforms(ShaderStage::Fragment, 0, Color{1, 0, 0, 1});
        for (int i = 0; i < 16; ++i) pass.draw(3);
    }
    Result<Fence> fence = commands.submitWithFence();
    REQUIRE(fence, "submit: %s", fence.error().c_str());
    device.wait(*fence);
    CHECK(device.isSignaled(*fence), "fence not signalled after wait");
    const std::optional<double> ms = device.gpuMilliseconds(*fence);
    if (device.caps().gpuTiming) {
        CHECK(ms && *ms > 0.0 && *ms < 1000.0, "GPU time %.4f ms", ms.value_or(-1.0));
        std::printf("  GPU time %.4f ms\n", ms.value_or(-1.0));
    } else {
        CHECK(!ms, "GPU time without Caps::gpuTiming");
    }
}

// A download recorded into a command buffer that someone else submits (the app's frame): its completion fence,
// taken before the submit, signals once submit or submitWithFence has run it, and never after a cancel.
QUENCH_TEST(completion_fence) {
    QUENCH_GPU_DEVICE(device);
    const std::int64_t liveBefore = device.liveResources();
    Result<Texture> target = device.createTexture({.usage = TextureUsage::ColorTarget, .width = 4, .height = 4});
    Result<TransferBuffer> transfer =
        device.createTransferBuffer({.direction = TransferDirection::Download, .size = 4 * 4 * 4});
    REQUIRE(target && transfer, "creation failed");
    const auto record = [&](CommandBuffer& commands, Color clear) {
        commands.beginRenderPass(ColorTarget{.texture = *target, .clear = clear}).end();
        CopyPass copy = commands.beginCopyPass();
        copy.download({.texture = *target}, *transfer, 0);
    };
    const auto red = [&]() {
        const std::span<std::byte> data = transfer->map(false);
        const std::uint8_t first = data.empty() ? 0 : std::uint8_t(data[0]);
        transfer->unmap();
        return first;
    };

    {
        CommandBuffer commands = device.acquireCommandBuffer();
        REQUIRE(commands, "no command buffer");
        record(commands, Color{1, 0, 0, 1});
        Fence fence = commands.completionFence();
        CHECK(fence && !device.isSignaled(fence), "signalled before the submit");
        Result<void> submitted = commands.submit();
        REQUIRE(submitted, "submit: %s", submitted.error().c_str());
        device.wait(fence);
        CHECK(device.isSignaled(fence), "not signalled after wait");
        CHECK(red() == 255, "red %u after submit", unsigned(red()));
    }
    {
        CommandBuffer commands = device.acquireCommandBuffer();
        record(commands, Color{0.5f, 0, 0, 1});
        Fence early = commands.completionFence();
        Result<Fence> late = commands.submitWithFence();
        REQUIRE(late, "submit: %s", late.error().c_str());
        device.wait(early);
        CHECK(device.isSignaled(early) && device.isSignaled(*late), "the two handles disagree");
        CHECK(red() > 100 && red() < 160, "red %u after submitWithFence", unsigned(red()));
        device.gpuMilliseconds(early);
    }
    {
        CommandBuffer commands = device.acquireCommandBuffer();
        record(commands, Color{0, 0, 0, 1});
        Fence fence = commands.completionFence();
        commands.cancel();
        device.wait(fence);
        CHECK(!device.isSignaled(fence), "signalled after a cancel");
    }
    {
        Fence fence;
        {
            CommandBuffer commands = device.acquireCommandBuffer();
            record(commands, Color{0, 0, 0, 1});
            fence = commands.completionFence();
        }
        CHECK(!device.isSignaled(fence), "signalled after the command buffer was dropped");
    }
    *target = {};
    *transfer = {};
    CHECK(device.liveResources() == liveBefore, "%lld live, %lld before",
          static_cast<long long>(device.liveResources()), static_cast<long long>(liveBefore));
}

QUENCH_TEST(gpu_time_needs_both_times) {
    using gpu::detail::commandBufferMilliseconds;
    CHECK(!commandBufferMilliseconds(0.0, 627037.98), "a start of 0 (the host's uptime as the GPU time)");
    CHECK(!commandBufferMilliseconds(627037.98, 0.0), "an end of 0");
    CHECK(!commandBufferMilliseconds(0.0, 0.0), "no times");
    CHECK(!commandBufferMilliseconds(5.0, 5.0) && !commandBufferMilliseconds(5.0, 4.0), "an end not after the start");
    CHECK(!commandBufferMilliseconds(std::nan(""), 5.0) && !commandBufferMilliseconds(5.0, std::nan("")), "NaN");
    const std::optional<double> ms = commandBufferMilliseconds(627037.5, 627037.502);
    CHECK(ms && std::abs(*ms - 2.0) < 1e-6, "%.9f ms", ms.value_or(-1.0));
}

// Frames in flight read as the app reads them: a fence polled until it is signalled, then its GPU time. The status
// of a Metal command buffer could read completed before its times were set (about 1 in 3000 such frames on the M4
// Pro), which reported the host's uptime as the frame's GPU time.
QUENCH_TEST(gpu_timing_frames_in_flight) {
    QUENCH_GPU_DEVICE(device);
    Result<Texture> target = device.createTexture({.usage = TextureUsage::ColorTarget, .width = 64, .height = 64});
    REQUIRE(target, "creation failed");
    constexpr int kFrames = 12000;
    constexpr std::size_t kInFlight = 3;
    struct Frame {
        std::optional<Fence> fence;
        bool empty = false;
    };
    std::array<Frame, kInFlight> frames;
    int timed = 0, untimed = 0, emptyUntimed = 0, wrong = 0;
    double longest = 0.0;
    const auto read = [&](Frame& frame) {
        while (!device.isSignaled(*frame.fence)) {}
        const std::optional<double> ms = device.gpuMilliseconds(*frame.fence);
        if (!ms)
            ++(frame.empty ? emptyUntimed : untimed);
        else if (*ms <= 0.0 || *ms > 1000.0)
            ++wrong;
        else
            ++timed;
        longest = std::max(longest, ms.value_or(0.0));
        frame.fence.reset();
    };
    for (int i = 0; i < kFrames; ++i) {
        Frame& frame = frames[std::size_t(i) % kInFlight];
        if (frame.fence) read(frame);
        CommandBuffer commands = device.acquireCommandBuffer();
        frame.empty = i % 7 == 3; // nothing recorded: may have no GPU time
        if (!frame.empty) commands.beginRenderPass(ColorTarget{.texture = *target, .clear = {0, 0, 1, 1}});
        Result<Fence> fence = commands.submitWithFence();
        REQUIRE(fence, "submit: %s", fence.error().c_str());
        frame.fence = std::move(*fence);
    }
    for (Frame& frame : frames)
        if (frame.fence) read(frame);
    std::printf("  %d timed, %d without a time (%d empty), %d wrong; longest %.4f ms\n", timed, untimed + emptyUntimed,
                emptyUntimed, wrong, longest);
    CHECK(wrong == 0, "%d frames with a GPU time outside 0 .. 1000 ms (longest %.1f ms)", wrong, longest);
    if (device.caps().gpuTiming)
        CHECK(untimed == 0, "%d frames with a pass without a GPU time", untimed);
    else
        CHECK(timed == 0, "%d GPU times without Caps::gpuTiming", timed);
}

QUENCH_TEST(gpu_pass_timing) {
    QUENCH_GPU_DEVICE(device);
    Result<Texture> target = device.createTexture({.usage = TextureUsage::ColorTarget, .width = 512, .height = 512});
    Result<Buffer> buffer = device.createBuffer({.usage = BufferUsage::Vertex, .size = 1 << 20});
    Result<TransferBuffer> transfer = device.createTransferBuffer({.size = 1 << 20});
    const ColorTargetDesc color{.format = TextureFormat::Rgba8Unorm};
    Result<GraphicsPipeline> pipeline = device.createPipeline({.vertexShader = shaders::render.find("fullscreen_vs"),
                                                               .fragmentShader = shaders::render.find("uniform_fs"),
                                                               .colorTargets = {&color, 1}});
    REQUIRE(target && buffer && transfer && pipeline, "creation failed");
    const auto draw = [&](CommandBuffer& commands, int draws) {
        RenderPass pass = commands.beginRenderPass(ColorTarget{.texture = *target});
        pass.bindPipeline(*pipeline);
        pass.pushUniforms(ShaderStage::Fragment, 0, Color{1, 0, 0, 1});
        for (int i = 0; i < draws; ++i) pass.draw(3);
    };

    // Off by default: a command buffer acquired before setPassTiming(true) records no ranges.
    CHECK(!device.passTiming(), "pass timing on by default");
    {
        CommandBuffer untimed = device.acquireCommandBuffer();
        untimed.beginTiming("off");
        draw(untimed, 1);
        untimed.endTiming();
        Result<Fence> f = untimed.submitWithFence();
        REQUIRE(f, "submit: %s", f.error().c_str());
        device.wait(*f);
        CHECK(device.gpuTimings(*f).empty(), "ranges recorded with pass timing off");
    }
    device.setPassTiming(true);
    CHECK(device.passTiming() == device.caps().gpuPassTiming, "passTiming() %d", int(device.passTiming()));

    // Ranges "a" and "b" at the top level, "c" inside "b", "empty" without a pass (left out of the results).
    CommandBuffer commands = device.acquireCommandBuffer();
    commands.beginTiming("a");
    draw(commands, 16);
    commands.endTiming();
    commands.beginTiming("b");
    commands.beginCopyPass().upload(*transfer, 0, *buffer, 0, 1 << 20);
    commands.beginTiming("c");
    draw(commands, 32);
    commands.endTiming();
    commands.endTiming();
    commands.beginTiming("empty");
    commands.endTiming();
    Result<Fence> fence = commands.submitWithFence();
    REQUIRE(fence, "submit: %s", fence.error().c_str());
    device.wait(*fence);

    const std::vector<GpuTiming> timings = device.gpuTimings(*fence);
    if (!device.caps().gpuPassTiming) {
        CHECK(timings.empty(), "%zu ranges without Caps::gpuPassTiming", timings.size());
        return;
    }
    REQUIRE(timings.size() == 3, "%zu ranges", timings.size());
    const std::optional<double> ms = device.gpuMilliseconds(*fence);
    REQUIRE(ms, "no GPU time");
    const char* names[] = {"a", "b", "c"};
    const std::uint32_t depths[] = {0, 0, 1};
    for (std::size_t i = 0; i < 3; ++i) {
        const GpuTiming& t = timings[i];
        std::printf("  %s: %.4f ms busy, %.4f .. %.4f ms\n", t.name.c_str(), t.milliseconds, t.startMilliseconds,
                    t.endMilliseconds);
        CHECK(t.name == names[i] && t.depth == depths[i], "range %zu: '%s' at depth %u", i, t.name.c_str(), t.depth);
        CHECK(t.milliseconds > 0.0 && t.milliseconds <= t.endMilliseconds - t.startMilliseconds + 1e-6,
              "'%s': %.4f ms busy in %.4f .. %.4f ms", names[i], t.milliseconds, t.startMilliseconds,
              t.endMilliseconds);
        // Within the command buffer's GPU time (another clock: a margin for its rounding).
        CHECK(t.startMilliseconds >= 0.0 && t.endMilliseconds <= *ms * 1.05 + 0.01,
              "'%s' at %.4f .. %.4f ms, command buffer %.4f ms", names[i], t.startMilliseconds, t.endMilliseconds, *ms);
    }
    CHECK(timings[2].milliseconds <= timings[1].milliseconds &&
              timings[2].startMilliseconds >= timings[1].startMilliseconds &&
              timings[2].endMilliseconds <= timings[1].endMilliseconds,
          "c outside b");
    std::printf("  command buffer %.4f ms\n", *ms);
}
