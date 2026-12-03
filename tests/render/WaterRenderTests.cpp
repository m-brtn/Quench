// The scene's water in a frame (docs/water.md): small offscreen renders checked by their pixels. The waves evaluated
// on the GPU against the CPU's, the bed's colour through shallow and deep water, what stands above the water, the
// glow of a lamp in the water, and the fallbacks.

#include "GpuTest.h"
#include "render/Effects.h"

#include <quench/render/MeshBuilder.h>
#include <quench/render/Renderer.h>
#include <quench/water/Water.h>

#include <glm/ext/matrix_transform.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace quench;
using namespace quench::render;
using test::Rgba8;

namespace {

constexpr std::uint32_t kSize = 96;

Result<gpu::Texture> makeTarget(gpu::Device& device) {
    return device.createTexture({.format = gpu::TextureFormat::Rgba8Unorm,
                                 .usage = gpu::TextureUsage::ColorTarget,
                                 .width = kSize,
                                 .height = kSize,
                                 .name = "water test target"});
}

// Nothing that varies between frames or blurs across pixels.
RenderSettings plainSettings(Water water, bool compute = true) {
    RenderSettings s;
    s.antiAliasing = AntiAliasing::None;
    s.bloom = false;
    s.shadowCascades = 0;
    s.vignette = 0.0f;
    s.dither = false;
    s.water = water;
    s.waterCompute = compute;
    return s;
}

std::vector<Rgba8> renderOnce(gpu::Device& device, Renderer& renderer, Scene& scene, const View& view,
                              const gpu::Texture& target) {
    gpu::CommandBuffer commands = device.acquireCommandBuffer();
    renderer.render(scene, view, commands, target);
    CHECK(commands.submit(), "submit");
    return test::readRgba8(device, target);
}

Rgba8 at(const std::vector<Rgba8>& pixels, int x, int y) { return pixels[std::size_t(y) * kSize + std::size_t(x)]; }

// The mean of a square of pixels around a place.
glm::vec3 meanAround(const std::vector<Rgba8>& pixels, int cx, int cy, int reach = 4) {
    glm::vec3 sum(0.0f);
    int count = 0;
    for (int y = cy - reach; y <= cy + reach; ++y)
        for (int x = cx - reach; x <= cx + reach; ++x) {
            const Rgba8 c = at(pixels, x, y);
            sum += glm::vec3(c.r, c.g, c.b);
            ++count;
        }
    return sum / float(count);
}

} // namespace

// The waves the compute passes make are the waves water::Surface makes on the CPU: the same picture either way.
QUENCH_TEST(renderer_water_waves_on_gpu_and_cpu) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(4.0f),
                    .direction = glm::normalize(glm::vec3(-0.5f, -0.6f, 0.4f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 9.0f;
    desc.sea.swellHeight = 0.5f;
    desc.look.foam = 0.0f; // the foam's lace breaks up by the pixel: not the waves' business
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 6.0f, 0.0f), glm::vec3(0.0f, 0.0f, -22.0f), glm::vec3(0, 1, 0)),
                    .fovY = 0.9f,
                    .nearPlane = 0.1f,
                    .time = 37.25};

    const std::vector<Rgba8> onGpu = renderOnce(device, *renderer, scene, view, *target);
    const RenderStats gpuStats = renderer->stats();
    const bool compute = device.caps().computeShaders;
    CHECK(gpuStats.water == Water::Low && gpuStats.waterModes == 64, "water %d with %u modes", int(gpuStats.water),
          gpuStats.waterModes);
    CHECK(gpuStats.waterCompute == compute, "waves on the GPU: %d, compute shaders: %d", int(gpuStats.waterCompute),
          int(compute));
    CHECK(gpuStats.waterRings >= 4 && gpuStats.waterTriangles > 10000u, "%u rings, %u triangles", gpuStats.waterRings,
          gpuStats.waterTriangles);
    const water::Waves waves(desc.sea, {.cascades = 4, .resolution = 64});
    CHECK(std::abs(gpuStats.waterHeight - waves.significantHeight()) < 1e-3f, "wave height %.3f, the waves' %.3f",
          double(gpuStats.waterHeight), double(waves.significantHeight()));

    // A renderer of its own for the CPU's waves: nothing of the first one's textures is left in the picture.
    Result<Renderer> second = Renderer::create(device, plainSettings(Water::Low, false));
    REQUIRE(second, "%s", second.error().c_str());
    const std::vector<Rgba8> onCpu = renderOnce(device, *second, scene, view, *target);
    CHECK(!second->stats().waterCompute && second->stats().water == Water::Low, "the waves from the CPU");
    CHECK(!second->effects().waterCompute, "the effect says so");

    // The picture is water with waves in it (the lower half), not one colour.
    int lowest = 255, highest = 0;
    for (std::uint32_t y = kSize / 2 + 8; y < kSize; ++y)
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const Rgba8 c = at(onGpu, int(x), int(y));
            lowest = std::min(lowest, int(c.b));
            highest = std::max(highest, int(c.b));
        }
    CHECK(highest - lowest > 24, "waves show in the water: blue from %d to %d", lowest, highest);

    double difference = 0.0;
    int far = 0;
    for (std::size_t i = 0; i < onGpu.size(); ++i) {
        const int d = std::max(
            {std::abs(onGpu[i].r - onCpu[i].r), std::abs(onGpu[i].g - onCpu[i].g), std::abs(onGpu[i].b - onCpu[i].b)});
        difference += double(d);
        if (d > 12) ++far;
    }
    difference /= double(onGpu.size());
    std::printf("  CPU against GPU: %.3f levels on average, %d of %zu pixels more than 12 apart\n", difference, far,
                onGpu.size());
    CHECK(difference < 1.0, "the CPU's waves look like the GPU's: %.3f levels apart on average", difference);
    CHECK(far < int(onGpu.size() / 100), "%d pixels far apart", far);

    // Off, and with no water in the scene: none drawn.
    renderer->setSettings(plainSettings(Water::Off));
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().water == Water::Off && renderer->stats().waterTriangles == 0, "water off");
    renderer->setSettings(plainSettings(Water::Low));
    scene.clearWater();
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().water == Water::Off, "no water in the scene");
}

// Still water over a pale bed, seen from straight above under a high sun: the bed shows through the shallow water
// almost as it is, a little less red; under eight metres red is gone and what is left is blue-green and darker.
QUENCH_TEST(renderer_water_colours_the_bed_by_depth) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment e;
    e.skyAmbient = e.groundAmbient = glm::vec3(0.0f);
    e.skyZenith = e.skyHorizon = e.skyGround = e.sunGlow = e.sunDisc = glm::vec3(0.0f);
    e.atmosphere = 0.0f;
    scene.setEnvironment(e);
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.05f, -1.0f, 0.05f))});
    Result<MeshId> plane = scene.addMesh(planeMesh(glm::vec2(10.0f)).desc());
    REQUIRE(plane, "%s", plane.error().c_str());
    const MaterialId pale = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .roughness = 1.0f});
    // The left half 0.5 m under the level, the right half 8 m.
    scene.addInstance({.mesh = *plane,
                       .material = pale,
                       .transform = glm::translate(glm::mat4(1.0f), glm::vec3(-10.0f, -0.5f, 0.0f))});
    scene.addInstance({.mesh = *plane,
                       .material = pale,
                       .transform = glm::translate(glm::mat4(1.0f), glm::vec3(10.0f, -8.0f, 0.0f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f; // a flat calm
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 12.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
                    .fovY = 0.7f,
                    .nearPlane = 0.1f,
                    .time = 1.0};
    const int left = int(kSize) / 4, right = 3 * int(kSize) / 4, middle = int(kSize) / 2;

    const std::vector<Rgba8> wet = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().water == Water::Low, "water drawn");
    const glm::vec3 shallow = meanAround(wet, left, middle), deep = meanAround(wet, right, middle);
    renderer->setSettings(plainSettings(Water::Off));
    const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, view, *target);
    const glm::vec3 bare = meanAround(dry, left, middle);
    std::printf("  bare bed %.0f %.0f %.0f; under 0.5 m %.0f %.0f %.0f; under 8 m %.0f %.0f %.0f\n", double(bare.r),
                double(bare.g), double(bare.b), double(shallow.r), double(shallow.g), double(shallow.b), double(deep.r),
                double(deep.g), double(deep.b));
    CHECK(bare.r > 60.0f && std::abs(bare.r - bare.b) < 6.0f, "the bare bed is grey: %.0f %.0f %.0f", double(bare.r),
          double(bare.g), double(bare.b));
    CHECK(shallow.b > 0.8f * bare.b && shallow.b <= bare.b + 6.0f, "blue passes half a metre: %.0f of %.0f",
          double(shallow.b), double(bare.b));
    CHECK(shallow.r < 0.93f * shallow.b && shallow.r > 0.4f * shallow.b, "red is dimmed a little: %.0f against %.0f",
          double(shallow.r), double(shallow.b));
    CHECK(deep.r < 0.12f * bare.r, "no red comes back from 8 m: %.0f", double(deep.r));
    CHECK(deep.b > deep.g && deep.g > deep.r, "the deep is blue, then green: %.0f %.0f %.0f", double(deep.r),
          double(deep.g), double(deep.b));
    CHECK(deep.b < 0.9f * shallow.b && deep.b > 0.25f * shallow.b, "and darker: %.0f against %.0f", double(deep.b),
          double(shallow.b));
}

// What stands above the water keeps its pixels: the water is drawn behind it, and what it shows of the scene is
// what lies under it, not what stands in front.
QUENCH_TEST(renderer_water_leaves_what_is_above_it) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(3.0f),
                    .direction = glm::normalize(glm::vec3(0.3f, -0.8f, -0.5f))});
    Result<MeshId> box = scene.addMesh(boxMesh(glm::vec3(1.0f)).desc());
    REQUIRE(box, "%s", box.error().c_str());
    const MaterialId red = scene.addMaterial({.baseColor = glm::vec4(0.9f, 0.05f, 0.05f, 1.0f), .roughness = 0.9f});
    // A box that floats over the water, between the viewer and the sea.
    scene.addInstance(
        {.mesh = *box, .material = red, .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 3.0f, -8.0f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 6.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 4.0f, 0.0f), glm::vec3(0.0f, 2.2f, -8.0f), glm::vec3(0, 1, 0)),
                    .fovY = 0.9f,
                    .nearPlane = 0.1f,
                    .time = 5.0};

    const std::vector<Rgba8> wet = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().water == Water::Low, "water drawn");
    renderer->setSettings(plainSettings(Water::Off));
    const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, view, *target);

    // The box: red in both, the same pixels.
    int boxPixels = 0, changed = 0, redInWater = 0, waterPixels = 0;
    for (std::uint32_t y = 0; y < kSize; ++y)
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const Rgba8 a = at(dry, int(x), int(y)), b = at(wet, int(x), int(y));
            const bool isBox = a.r > 60 && a.r > 3 * a.b;
            if (isBox) {
                ++boxPixels;
                if (std::abs(a.r - b.r) > 2 || std::abs(a.g - b.g) > 2 || std::abs(a.b - b.b) > 2) ++changed;
            } else if (y > kSize * 3 / 4) {
                // Below the horizon and the box: water, with none of the box's red bent into it.
                ++waterPixels;
                if (b.r > 60 && b.r > 3 * b.b) ++redInWater;
            }
        }
    std::printf("  %d box pixels, %d of them changed by the water; %d water pixels, %d red\n", boxPixels, changed,
                waterPixels, redInWater);
    CHECK(boxPixels > 150, "the box is in the picture: %d pixels", boxPixels);
    CHECK(changed == 0, "the water changes %d of the box's pixels", changed);
    CHECK(waterPixels > 1000 && redInWater == 0, "%d of %d water pixels show the box", redInWater, waterPixels);
    const glm::vec3 sea = meanAround(wet, int(kSize) / 2, int(kSize) - 8),
                    ground = meanAround(dry, int(kSize) / 2, int(kSize) - 8);
    CHECK(glm::distance(sea, ground) > 12.0f, "the water is drawn under the box: %.0f %.0f %.0f", double(sea.r),
          double(sea.g), double(sea.b));
}

// A lamp under the water at night: the water around it scatters its light toward the viewer, in the water's colour
// (green in a coastal sea, whose water takes the red and some of the blue), less the farther the line of sight
// passes it; a lamp over the water lights the water under it too.
QUENCH_TEST(renderer_water_glows_around_a_lamp) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment e;
    e.skyAmbient = e.groundAmbient = glm::vec3(0.0f);
    e.skyZenith = e.skyHorizon = e.skyGround = e.sunGlow = e.sunDisc = glm::vec3(0.0f);
    e.atmosphere = 0.0f;
    scene.setEnvironment(e);
    // Deep water with nothing under it, so all the light in the picture is the water's own.
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    desc.look.absorption = glm::vec3(0.52f, 0.11f, 0.12f);
    desc.look.scattering = glm::vec3(0.012f, 0.03f, 0.022f);
    scene.setWater(desc);
    LightDesc lamp{.type = LightType::Point,
                   .color = glm::vec3(1.0f),
                   .intensity = 60.0f,
                   .position = glm::vec3(0.0f, -2.0f, 0.0f),
                   .range = 12.0f};
    const LightId light = scene.addLight(lamp);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // From 10 m straight over the lamp: the picture is 7.3 m of water across, a pixel 7.6 cm.
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
                    .fovY = 0.7f,
                    .nearPlane = 0.1f,
                    .time = 1.0};
    const int middle = int(kSize) / 2;
    const auto beside = [&](const std::vector<Rgba8>& pixels, float metres) {
        return meanAround(pixels, middle + int(std::lround(metres / 0.076f)), middle, 3);
    };

    const std::vector<Rgba8> lit = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().water == Water::Low, "water drawn");
    CHECK(renderer->stats().waterLights == 1, "%u lights on the water", renderer->stats().waterLights);
    const glm::vec3 near = beside(lit, 1.2f), mid = beside(lit, 2.2f), far = beside(lit, 3.2f);

    lamp.intensity = 0.0f;
    scene.setLight(light, lamp);
    const std::vector<Rgba8> dark = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterLights == 0, "%u lights on the water with the lamp off",
          renderer->stats().waterLights);
    const glm::vec3 off = beside(dark, 1.2f);

    lamp.intensity = 60.0f;
    lamp.position.y = 2.0f;
    scene.setLight(light, lamp);
    const std::vector<Rgba8> over = renderOnce(device, *renderer, scene, view, *target);
    const glm::vec3 under = beside(over, 1.2f);

    std::printf("  lamp 2 m under: 1.2 m beside it %.0f %.0f %.0f, 2.2 m %.0f %.0f %.0f, 3.2 m %.0f %.0f %.0f; off "
                "%.0f %.0f %.0f; 2 m over the water %.0f %.0f %.0f\n",
                double(near.r), double(near.g), double(near.b), double(mid.r), double(mid.g), double(mid.b),
                double(far.r), double(far.g), double(far.b), double(off.r), double(off.g), double(off.b),
                double(under.r), double(under.g), double(under.b));
    CHECK(off.r + off.g + off.b < 3.0f, "no light without the lamp: %.0f %.0f %.0f", double(off.r), double(off.g),
          double(off.b));
    CHECK(near.g > 60.0f, "the water glows beside the lamp: %.0f", double(near.g));
    CHECK(near.g > 1.08f * near.b && near.b > 2.0f * near.r, "green, then blue, little red: %.0f %.0f %.0f",
          double(near.r), double(near.g), double(near.b));
    CHECK(mid.g < 0.85f * near.g && far.g < 0.85f * mid.g && far.g > 4.0f,
          "the glow falls off with the distance: %.0f, %.0f, %.0f", double(near.g), double(mid.g), double(far.g));
    CHECK(mid.r / std::max(mid.g, 1.0f) < near.r / std::max(near.g, 1.0f) + 0.02f,
          "and loses its red on the way: %.2f at 1.2 m, %.2f at 2.2 m", double(near.r / std::max(near.g, 1.0f)),
          double(mid.r / std::max(mid.g, 1.0f)));
    CHECK(under.g > 12.0f && under.g < near.g,
          "a lamp over the water lights the water under it, less: %.0f against %.0f", double(under.g), double(near.g));
}

QUENCH_TEST(effects_water_falls_back) {
    using quench::render::detail::DeviceSupport;
    using quench::render::detail::selectEffects;
    RenderSettings s;
    s.water = Water::High;
    DeviceSupport support;
    support.water = true;
    support.waterCompute = true;
    ActiveEffects e = selectEffects(s, support);
    CHECK(e.water == Water::High && e.waterCompute, "water as asked for");
    support.waterCompute = false;
    e = selectEffects(s, support);
    CHECK(e.water == Water::High && !e.waterCompute, "without compute shaders the waves come from the CPU");
    s.waterCompute = false;
    support.waterCompute = true;
    CHECK(!selectEffects(s, support).waterCompute, "the CPU's waves when asked for");
    support.water = false;
    CHECK(selectEffects(s, support).water == Water::Off, "no water without a depth texture to sample");
    s.water = Water::Off;
    support.water = true;
    CHECK(selectEffects(s, support).water == Water::Off, "off");
}
