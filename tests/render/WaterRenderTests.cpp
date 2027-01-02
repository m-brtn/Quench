// The scene's water in a frame (docs/water.md): small offscreen renders checked by their pixels. The waves evaluated
// on the GPU against the CPU's, the bed's colour through shallow and deep water, what stands above the water, the
// glow of a lamp in the water, the shore's fading waves, the scene's reflection, caustics, a wake, the view from
// under the water, a water with an end, and the fallbacks.

#include "GpuTest.h"
#include "render/Effects.h"

#include <quench/render/MeshBuilder.h>
#include <quench/render/Projection.h>
#include <quench/render/Renderer.h>
#include <quench/water/Water.h>
#include <quench/weather/Weather.h>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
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

// The waves the compute passes make are the waves water::Surface makes on the CPU: the same picture either way. A long
// swell, which the CPU's 64 modes hold as well as the GPU's 128 (the short waves are compared by their height,
// renderer_water_low_keeps_the_waves and renderer_water_is_low_in_a_lee).
QUENCH_TEST(renderer_water_waves_on_gpu_and_cpu) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(4.0f),
                    .direction = glm::normalize(glm::vec3(-0.5f, -0.6f, 0.4f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    desc.sea.swellHeight = 1.0f;
    desc.sea.swellPeriod = 5.0f;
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
    CHECK(gpuStats.water == Water::Low && gpuStats.waterModes == (compute ? 128u : 64u), "water %d with %u modes",
          int(gpuStats.water), gpuStats.waterModes);
    CHECK(gpuStats.waterCompute == compute, "waves on the GPU: %d, compute shaders: %d", int(gpuStats.waterCompute),
          int(compute));
    CHECK(gpuStats.waterRings >= 4 && gpuStats.waterTriangles > 10000u, "%u rings, %u triangles", gpuStats.waterRings,
          gpuStats.waterTriangles);
    const water::Waves waves(desc.sea, {.cascades = 4, .resolution = compute ? 128 : 64});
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
    CHECK(difference < 2.0, "the CPU's waves look like the GPU's: %.3f levels apart on average", difference);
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

// Two columns in the same frame and a second view from higher up, with the bank now at the centre.
QUENCH_TEST(renderer_water_patch_stays_on_the_bed) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    auto bed = scene.addMesh(planeMesh(glm::vec2(40.f)).desc());
    REQUIRE(bed, "%s", bed.error().c_str());
    const MaterialId pale = scene.addMaterial({.emissive = glm::vec3(0.65f)});
    scene.addInstance(
        {.mesh = *bed, .material = pale, .transform = glm::translate(glm::mat4(1.f), glm::vec3(0, -2, 0))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.f;
    const auto sample = [&](float x, float height) {
        const View view{.view = glm::lookAt(glm::vec3(x, height, 0), glm::vec3(x, 0, 0), glm::vec3(0, 0, -1)),
                        .fovY = 2.f * std::atan(0.5f),
                        .nearPlane = 0.1f,
                        .time = 1.0};
        scene.setWater(desc);
        return renderOnce(device, *renderer, scene, view, *target);
    };
    const auto clear = sample(0, 16);
    desc.look.patches[0] = {{-4, 0}, {3, 5}, {0, 0, 1.6f}, {}};
    const auto low = sample(0, 16);
    const auto high = sample(-4, 32);
    const float ref = meanAround(clear, 24, 48, 2).b;
    const float left = meanAround(low, 24, 48, 2).b, centre = meanAround(high, 48, 48, 2).b;
    CHECK(ref - left > 40.f && ref - centre > 40.f, "blue absorbed over bank: %.1f -> %.1f and %.1f", ref, left,
          centre);
    CHECK(glm::distance(meanAround(low, 72, 48), meanAround(clear, 72, 48)) < 2.f, "clear water in the same view");
    CHECK(glm::distance(meanAround(high, 72, 48), meanAround(clear, 72, 48)) < 2.f, "same clear column from above");
}

// A water that clears over a deep bed has its colour by the depth, near the camera and over a kilometre away, where
// only the bed map's wide square reaches. Both beds are out of sight.
QUENCH_TEST(renderer_water_clears_over_a_deep_bed) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    // The sun stands square to the line between the two samples, or it would light them differently.
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(6.0f),
                    .direction = glm::normalize(glm::vec3(0.0f, -0.8f, 0.5f))});
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    auto bed = scene.addMesh(planeMesh(glm::vec2(2500.f)).desc());
    REQUIRE(bed, "%s", bed.error().c_str());
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.3f, 0.3f, 0.3f, 1.0f)});
    // A shelf 6 m down to the west, 90 m to the east.
    for (const float side : {-1.f, 1.f})
        scene.addInstance(
            {.mesh = *bed,
             .material = grey,
             .transform = glm::translate(glm::mat4(1.f), glm::vec3(side * 2500.f, side < 0.f ? -6.f : -90.f, 0)),
             .waterBed = true});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.f;
    desc.look.absorption = glm::vec3(0.9f);
    desc.look.scattering = glm::vec3(0.9f);
    desc.look.clearDepths = {8.f, 40.f};
    const auto sample = [&](float height) {
        const View view{.view = glm::lookAt(glm::vec3(0, height, 0), glm::vec3(0), glm::vec3(0, 0, -1)),
                        .fovY = 2.f * std::atan(0.5f),
                        .nearPlane = 0.1f,
                        .time = 1.0};
        scene.setWater(desc);
        return renderOnce(device, *renderer, scene, view, *target);
    };
    // Both samples lie three tenths of the eye's height from the edge between the beds.
    const auto west = [&](const std::vector<Rgba8>& image) { return meanAround(image, 18, 48); };
    const auto east = [&](const std::vector<Rgba8>& image) { return meanAround(image, 78, 48); };
    for (const float height : {60.f, 4200.f}) {
        desc.look.deepScattering = glm::vec3(1.f);
        const auto same = sample(height);
        const std::uint32_t shores = renderer->stats().waterBedLayers;
        CHECK(shores == 2, "a water of one colour draws no wide square: %u layers", shores);
        CHECK(glm::distance(west(same), east(same)) < 3.f, "one colour from %.0f m: %.1f and %.1f", double(height),
              double(west(same).g), double(east(same).g));
        desc.look.deepScattering = {0.1f, 0.1f, 0.6f};
        const auto clears = sample(height);
        CHECK(renderer->stats().waterBedLayers == 3, "the wide square: %u layers", renderer->stats().waterBedLayers);
        std::printf("  from %.0f m: shelf %.1f %.1f, deep %.1f %.1f (g b), before %.1f\n", double(height),
                    double(west(clears).g), double(west(clears).b), double(east(clears).g), double(east(clears).b),
                    double(east(same).g));
        CHECK(glm::distance(west(clears), west(same)) < 3.f, "the shelf keeps its colour from %.0f m", double(height));
        CHECK(east(same).g - east(clears).g > 25.f, "the deep darkens from %.0f m: %.1f to %.1f", double(height),
              double(east(same).g), double(east(clears).g));
        CHECK(east(clears).b - east(clears).g > 15.f, "and turns blue: g %.1f, b %.1f", double(east(clears).g),
              double(east(clears).b));
    }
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

// A veil that stands in still water fades towards its waterline with a softness, which cuts off a hard one.
QUENCH_TEST(renderer_water_meets_soft_edges) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const glm::vec3 eye(0.0f, 2.0f, 0.0f);
    const View view{.view = glm::lookAt(eye, glm::vec3(0.0f, 0.0f, -6.0f), glm::vec3(0, 1, 0)),
                    .fovY = 0.9f,
                    .nearPlane = 0.1f,
                    .time = 5.0};
    enum class Veil { None, Hard, Soft };
    const auto render = [&](Veil veil) {
        Scene scene(device);
        water::WaterDesc desc;
        desc.sea.windSpeed = 0.0f;
        scene.setWater(desc);
        if (veil != Veil::None) {
            Result<MeshId> plane = scene.addMesh(planeMesh(glm::vec2(1.5f)).desc());
            CHECK(plane, "plane");
            const MaterialId green = scene.addMaterial({.baseColor = {0, 0, 0, 1},
                                                        .emissive = {0, 1.5f, 0},
                                                        .blend = BlendMode::AlphaBlend,
                                                        .softness = veil == Veil::Soft ? 2.0f : 0.0f});
            const glm::mat4 upright = glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -6.0f)),
                                                  glm::radians(90.0f), glm::vec3(1, 0, 0));
            if (plane) scene.addInstance({.mesh = *plane, .material = green, .transform = upright});
        }
        return renderOnce(device, *renderer, scene, view, *target);
    };
    const std::vector<Rgba8> none = render(Veil::None), hard = render(Veil::Hard), soft = render(Veil::Soft);
    CHECK(renderer->stats().water == Water::Low, "water drawn");
    // How much of the veil shows at a height over the water.
    const auto share = [&](float height) {
        const glm::vec4 clip =
            reversedPerspective(view.fovY, 1.0f, view.nearPlane) * view.view * glm::vec4(0.0f, height, -6.0f, 1.0f);
        const int x = int(kSize / 2), y = int((0.5f - clip.y / clip.w * 0.5f) * float(kSize));
        const float bare = float(at(none, x, y).g);
        return (float(at(soft, x, y).g) - bare) / std::max(float(at(hard, x, y).g) - bare, 1.0f);
    };
    std::printf("  soft by hard 0.1 m over the water %.2f, 0.7 m %.2f\n", double(share(.1f)), double(share(.7f)));
    CHECK(share(.1f) < .5f, "it melts into the water: %.2f", double(share(.1f)));
    CHECK(share(.7f) > .95f, "it is whole above it: %.2f", double(share(.7f)));
}

// A red deck below still water. Only the moving interior should look like the dry reference.
QUENCH_TEST(renderer_water_dry_hull_follows_pose) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Result<MeshId> deck = scene.addMesh(planeMesh(glm::vec2(10.f)).desc());
    REQUIRE(deck, "%s", deck.error().c_str());
    const MaterialId red = scene.addMaterial({.emissive = glm::vec3(1.f, 0.f, 0.f)});
    scene.addInstance(
        {.mesh = *deck, .material = red, .transform = glm::translate(glm::mat4(1.f), glm::vec3(0, -2, 0))});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // Ten metres across the image.
    const View view{.view = glm::lookAt(glm::vec3(0, 10, 0), glm::vec3(0), glm::vec3(0, 0, -1)),
                    .fovY = 2.f * std::atan(0.5f),
                    .nearPlane = 0.1f,
                    .time = 1.0};
    const auto dry = renderOnce(device, *renderer, scene, view, *target);
    water::WaterDesc desc;
    desc.sea.windSpeed = 0;
    desc.look.absorption = glm::vec3(3.f);
    scene.setWater(desc);
    const auto wet = renderOnce(device, *renderer, scene, view, *target);
    CHECK(glm::distance(meanAround(wet, 48, 48), meanAround(dry, 48, 48)) > 40.f, "the sea hides the red deck");
    desc.dryHull = {.transform = glm::rotate(glm::mat4(1.f), 0.34f, glm::vec3(0, 0, 1)),
                    .halfLength = 3.f,
                    .halfHeight = 0.6f,
                    .halfWidths = {0.15f, 0.8f, 1.1f, 1.1f, 1.f}};
    scene.setWater(desc);
    const auto first = renderOnce(device, *renderer, scene, view, *target);
    const auto matches = [](const auto& a, const auto& b, int x, int y) {
        return glm::distance(meanAround(a, x, y, 1), meanAround(b, x, y, 1)) < 4.f;
    };
    CHECK(matches(first, dry, 48, 48) && matches(first, dry, 55, 69), "floor and stern dry");
    CHECK(matches(first, wet, 55, 24) && matches(first, wet, 62, 48), "sea beside the bow and beam");
    desc.dryHull.transform =
        glm::rotate(glm::translate(glm::mat4(1.f), glm::vec3(0, 0, 2)), 1.5708f, glm::vec3(0, 1, 0));
    scene.setWater(desc);
    const auto turned = renderOnce(device, *renderer, scene, view, *target);
    CHECK(matches(turned, wet, 48, 48) && matches(turned, dry, 69, 67), "no hole left behind after turning");
    desc.dryHull.transform[3].y = 1.f;
    scene.setWater(desc);
    const auto raised = renderOnce(device, *renderer, scene, view, *target);
    CHECK(matches(raised, wet, 69, 67), "water remains under the raised hull");
}

// The same deck under a level cut two metres wide each way. The sea meets it at three heights of its vee.
QUENCH_TEST(renderer_water_dry_hull_draws_in_to_the_keel) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Result<MeshId> deck = scene.addMesh(planeMesh(glm::vec2(10.f)).desc());
    REQUIRE(deck, "%s", deck.error().c_str());
    const MaterialId red = scene.addMaterial({.emissive = glm::vec3(1.f, 0.f, 0.f)});
    scene.addInstance(
        {.mesh = *deck, .material = red, .transform = glm::translate(glm::mat4(1.f), glm::vec3(0, -2, 0))});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0, 10, 0), glm::vec3(0), glm::vec3(0, 0, -1)),
                    .fovY = 2.f * std::atan(0.5f),
                    .nearPlane = 0.1f,
                    .time = 1.0};
    const auto dry = renderOnce(device, *renderer, scene, view, *target);
    water::WaterDesc desc;
    desc.sea.windSpeed = 0;
    desc.look.absorption = glm::vec3(3.f);
    scene.setWater(desc);
    const auto wet = renderOnce(device, *renderer, scene, view, *target);
    const auto matches = [](const auto& a, const auto& b, int x, int y) {
        return glm::distance(meanAround(a, x, y, 1), meanAround(b, x, y, 1)) < 4.f;
    };
    // The bottom of the cut `deep` metres under the sea. 9.6 pixels to the metre: 1.7 m and 1 m abeam.
    const auto at = [&](float deep, float vee) {
        desc.dryHull = {.transform = glm::translate(glm::mat4(1.f), glm::vec3(0, 1.f - deep, 0)),
                        .halfLength = 3.f,
                        .halfHeight = 1.f,
                        .halfWidths = {2.f, 2.f, 2.f, 2.f, 2.f},
                        .keelWidths = {.2f, .2f, .2f, .2f, .2f},
                        .veeHeight = vee};
        scene.setWater(desc);
        return renderOnce(device, *renderer, scene, view, *target);
    };
    const auto low = at(.1f, 1.f), middle = at(.6f, 1.f), high = at(1.2f, 1.f), upright = at(.1f, 0.f);
    CHECK(matches(low, dry, 48, 48) && matches(low, wet, 58, 48) && matches(low, wet, 38, 48), "narrow at the keel");
    CHECK(matches(middle, dry, 58, 48) && matches(middle, wet, 64, 48), "wider halfway up");
    CHECK(matches(high, dry, 64, 48) && matches(high, dry, 32, 48) && matches(high, wet, 70, 48), "full over the vee");
    CHECK(matches(upright, dry, 64, 48), "upright sides without a vee");

    // A wide deck over a narrow vee and two steps aft of the transom. Leave water in the widening gap between them.
    auto& hull = desc.dryHull;
    hull = {.halfLength = 1.5f,
            .halfHeight = 1.f,
            .halfWidths = {2.f, 2.f, 2.f, 2.f, 2.f},
            .keelWidths = {.2f, .2f, .2f, .2f, .2f},
            .veeHeight = 2.f};
    hull.shelves[0] = {.outer = 2.2f, .bottom = -.2f, .bow = -1.f, .stern = 1.f};
    hull.shelves[3] = {.inner = .3f, .outer = 2.8f, .bottom = -.1f, .bow = 1.1f, .stern = 3.8f, .innerSlope = .7f};
    scene.setWater(desc);
    const auto steps = renderOnce(device, *renderer, scene, view, *target);
    CHECK(matches(steps, dry, 66, 48) && matches(steps, wet, 72, 48), "wide deck stops at its outer edge");
    CHECK(matches(steps, dry, 61, 67) && matches(steps, dry, 34, 67), "both steps dry beyond the transom");
    CHECK(matches(steps, wet, 48, 67) && matches(steps, wet, 61, 79) && matches(steps, dry, 70, 79),
          "the gap between the steps opens astern");
    CHECK(matches(steps, wet, 70, 88), "water behind the steps");
    hull.transform[3].y = .4f;
    scene.setWater(desc);
    const auto under = renderOnce(device, *renderer, scene, view, *target);
    CHECK(matches(under, wet, 66, 48) && matches(under, wet, 61, 67) && matches(under, dry, 48, 48),
          "water remains under the shelves while the keel is immersed");
    hull.transform[3].y = 0.f;
    hull.halfLength = 0.f;
    scene.setWater(desc);
    const auto disabled = renderOnce(device, *renderer, scene, view, *target);
    CHECK(matches(disabled, wet, 66, 48) && matches(disabled, wet, 61, 67), "disabling the hull disables its shelves");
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

// A lamp that rides over the water's rest level under a crest, as a boat's does in a storm: the glow around it is
// smooth. (With the share of the lamp's way that is in the water taken at the rest level, each of the glow's samples
// along a line of sight left a step along a level line of the waves.)
QUENCH_TEST(renderer_water_glow_has_no_steps_over_waves) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment e;
    e.skyAmbient = e.groundAmbient = glm::vec3(0.0f);
    e.skyZenith = e.skyHorizon = e.skyGround = e.sunGlow = e.sunDisc = glm::vec3(0.0f);
    e.atmosphere = 0.0f;
    scene.setEnvironment(e);
    water::WaterDesc desc;
    desc.sea.windSpeed = 20.0f;
    desc.sea.swellHeight = 4.0f;
    desc.sea.swellPeriod = 9.0f;
    desc.sea.choppiness = 0.6f; // no folded crests: their edges are not the glow's
    desc.look.absorption = glm::vec3(0.52f, 0.11f, 0.12f);
    desc.look.scattering = glm::vec3(0.012f, 0.03f, 0.022f);
    desc.look.foam = 0.0f;
    scene.setWater(desc);
    // The highest water within 120 m at the view's time, and a lamp a metre under it.
    const double time = 12.0;
    const water::Waves waves(desc.sea, {.cascades = 4, .resolution = 64});
    water::Surface surface;
    surface.evaluate(waves, time, 4, 64);
    glm::vec2 crest(0.0f);
    float top = -1e9f;
    for (float z = -120.0f; z <= 120.0f; z += 1.5f)
        for (float x = -120.0f; x <= 120.0f; x += 1.5f) {
            const float h = surface.height({x, z});
            if (h > top) {
                top = h;
                crest = {x, z};
            }
        }
    REQUIRE(top > 1.6f, "a crest of %.2f m", double(top));
    const glm::vec3 lampAt(crest.x, top - 1.0f, crest.y);
    scene.addLight(
        {.type = LightType::Point, .color = glm::vec3(1.0f), .intensity = 600.0f, .position = lampAt, .range = 30.0f});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // From 12 m straight over the crest: the picture is about 13 m of water across, a pixel 14 cm.
    const View view{.view = glm::lookAt(glm::vec3(crest.x, top + 12.0f, crest.y), glm::vec3(crest.x, top, crest.y),
                                        glm::vec3(0, 0, -1)),
                    .fovY = 1.0f,
                    .nearPlane = 0.1f,
                    .time = time};
    const std::vector<Rgba8> lit = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterLights == 1, "%u lights on the water", renderer->stats().waterLights);
    // The largest step between two neighbouring pixels of the glow, as a share of the brighter one, away from the
    // lamp itself (where the glow is steep) and from the dark.
    const int middle = int(kSize) / 2;
    float largest = 0.0f;
    int counted = 0, bright = 0;
    for (int y = 1; y < int(kSize) - 1; ++y)
        for (int x = 1; x < int(kSize) - 1; ++x) {
            const int dx = x - middle, dy = y - middle;
            if (dx * dx + dy * dy < 12 * 12) continue;
            const float here = float(at(lit, x, y).g);
            if (here < 40.0f) continue;
            ++bright;
            for (const float there : {float(at(lit, x + 1, y).g), float(at(lit, x, y + 1).g)}) {
                if (there < 40.0f) continue;
                largest = std::max(largest, std::abs(here - there) / std::max(here, there));
                ++counted;
            }
        }
    std::printf("  a crest of %.2f m, the lamp %.2f m over the rest level; %d bright pixels, the largest step between "
                "two of them %.3f\n",
                double(top), double(lampAt.y), bright, double(largest));
    CHECK(bright > 800 && counted > 1200, "the glow covers the picture: %d pixels", bright);
    CHECK(largest < 0.12f, "the glow has no steps: the largest %.3f of the brighter pixel", double(largest));
}

namespace {

// A black sky and no ambient light: what is in the picture is the sun's light and the water's own.
Environment sunOnly() {
    Environment e;
    e.skyAmbient = e.groundAmbient = glm::vec3(0.0f);
    e.skyZenith = e.skyHorizon = e.skyGround = e.sunGlow = e.sunDisc = glm::vec3(0.0f);
    e.atmosphere = 0.0f;
    return e;
}

// The pixels of two pictures that differ by more than `levels` in a channel.
int changedPixels(const std::vector<Rgba8>& a, const std::vector<Rgba8>& b, int levels = 2) {
    int changed = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::abs(a[i].r - b[i].r) > levels || std::abs(a[i].g - b[i].g) > levels ||
            std::abs(a[i].b - b[i].b) > levels)
            ++changed;
    return changed;
}

} // namespace

// Rotate only the weather wind. With no gusts the wave spectrum stays fixed, so the change
// seen from directly above must come from the wind acting on remnant foam.
QUENCH_TEST(renderer_water_gale_streaks_follow_wind) {
    QUENCH_GPU_DEVICE(device);
    const RenderSettings settings = plainSettings(Water::Medium);
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment e = sunOnly();
    e.skyAmbient = glm::vec3(1.0f);
    scene.setEnvironment(e);
    water::WaterDesc desc;
    desc.sea.windSpeed = 19.0f;
    desc.sea.choppiness = 1.15f;
    scene.setWater(desc);
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0, 40, 0), glm::vec3(0), glm::vec3(0, 0, -1)),
                    .fovY = 0.9f,
                    .nearPlane = 0.1f,
                    .time = 3.0};
    const auto capture = [&](float speed, glm::vec2 dir) {
        weather::Weather wind(
            weather::Settings{.coverage = 0.f, .cirrus = 0.f, .wind = {.direction = dir, .speed = speed}});
        scene.setWeather(wind);
        return renderOnce(device, *renderer, scene, view, *target);
    };
    // Build the recent compression history before freezing the spectrum.
    View warm = view;
    for (int i = 0; i < 24; ++i) {
        warm.time = view.time - (24 - i) / 30.0;
        renderOnce(device, *renderer, scene, warm, *target);
    }
    const auto east = capture(40.f, {1, 0});
    const auto south = capture(40.f, {0, 1});
    REQUIRE(east.size() == kSize * kSize && south.size() == east.size(), "gale captures");
    const int changed = changedPixels(east, south, 5);
    CHECK(changed > 12, "wind changed the streaks at %d pixels", changed);
    const auto breeze = capture(8.f, {1, 0});
    const auto across = capture(8.f, {0, 1});
    REQUIRE(breeze.size() == east.size() && across.size() == east.size(), "breeze captures");
    CHECK(changedPixels(breeze, across) == 0, "no streaks in a breeze");
    desc.look.whitecaps = 0.f;
    scene.setWater(desc);
    const auto bare = capture(40.f, {1, 0});
    const auto turned = capture(40.f, {0, 1});
    REQUIRE(bare.size() == east.size() && turned.size() == east.size(), "bare captures");
    CHECK(changedPixels(bare, turned) == 0, "no streaks without whitecaps");
}

// From high up the open sea shows fields of wind and lulls (WaterLook::windPatches). They change the picture without
// making the sea as a whole much lighter or darker, and a water with an end has none.
QUENCH_TEST(renderer_water_wind_patches) {
    QUENCH_GPU_DEVICE(device);
    const RenderSettings settings = plainSettings(Water::Medium);
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment e = sunOnly();
    e.skyAmbient = glm::vec3(0.4f);
    scene.setEnvironment(e);
    water::WaterDesc desc;
    desc.sea.windSpeed = 7.0f;
    desc.look.scattering = glm::vec3(0.02f, 0.05f, 0.05f); // a pale sea: the frame has no bright sky to mirror
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0, 300, 500), glm::vec3(0), glm::vec3(0, 1, 0)),
                    .fovY = 0.9f,
                    .nearPlane = 0.1f,
                    .time = 3.0};
    const auto capture = [&](float patches) {
        desc.look.windPatches = patches;
        scene.setWater(desc);
        return renderOnce(device, *renderer, scene, view, *target);
    };
    const auto even = capture(0.0f), patchy = capture(1.0f);
    REQUIRE(even.size() == kSize * kSize && patchy.size() == even.size(), "captures of the sea");
    const int changed = changedPixels(even, patchy, 3);
    CHECK(changed > int(even.size()) / 20, "the wind's patches show at %d pixels", changed);
    const auto green = [](const auto& image) {
        double sum = 0.0;
        for (const auto& p : image) sum += p.g;
        return sum / double(image.size());
    };
    const double a = green(even), b = green(patchy);
    CHECK(std::abs(a - b) < 0.15 * a, "the sea's mean stays: green %.1f and %.1f", a, b);
    desc.halfExtent = glm::vec2(200.0f);
    const auto pond = capture(0.0f), still = capture(1.0f);
    REQUIRE(pond.size() == even.size() && still.size() == even.size(), "captures of a pond");
    CHECK(changedPixels(pond, still) == 0, "no patches on a water with an end");
}

// Where it rains on the water each drop leaves a splash beside its rings: white water for an instant where it fell,
// lit as the foam is.
QUENCH_TEST(renderer_water_shows_the_rains_splashes) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings(Water::Low);
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    // Grey light from every side and a black sky: the rings have nothing to mirror, the splashes are lit.
    Environment e;
    e.skyAmbient = e.groundAmbient = glm::vec3(1.0f);
    e.skyZenith = e.skyHorizon = e.skyGround = e.sunGlow = e.sunDisc = glm::vec3(0.0f);
    e.atmosphere = 0.0f;
    scene.setEnvironment(e);
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    scene.setWater(desc);
    weather::Weather w(weather::Settings{.coverage = 0.0f, .cirrus = 0.0f, .wind = {.speed = 0.0f}});
    w.addCell({.position = {0.0f, 0.0f}, .radius = 8000.0f, .precipitation = 1.0f, .drifts = false});
    w.setTime(4000.0);
    scene.setWeather(w);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // From 0.4 m straight over the water: the picture is 29 cm across, a pixel 3 mm. The falling drops' streaks fade
    // out this near the camera, and their crowns land on solid ground only.
    View view{.view = glm::lookAt(glm::vec3(0.0f, 0.4f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
              .fovY = 0.7f,
              .nearPlane = 0.05f,
              .time = 1.0};
    int splashed = 0, frames = 0, changedDry = 0;
    for (int k = 0; k < 12; ++k) {
        view.time = 1.0 + 0.13 * double(k);
        settings.rain = Rain::Off;
        renderer->setSettings(settings);
        const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, view, *target);
        const std::vector<Rgba8> again = renderOnce(device, *renderer, scene, view, *target);
        settings.rain = Rain::High;
        renderer->setSettings(settings);
        std::vector<Rgba8> wet;
        for (int frame = 0; frame < 3; ++frame) wet = renderOnce(device, *renderer, scene, view, *target);
        int here = 0;
        for (std::size_t i = 0; i < wet.size(); ++i) {
            if (int(wet[i].g) > int(dry[i].g) + 60) ++here;
            if (int(again[i].g) > int(dry[i].g) + 60) ++changedDry;
        }
        splashed += here;
        frames += here > 0 ? 1 : 0;
    }
    std::printf("  splashes in %d of 12 pictures, %d pixels in all; %d without rain\n", frames, splashed, changedDry);
    CHECK(changedDry == 0, "still water without rain: %d pixels", changedDry);
    CHECK(frames >= 4 && splashed > 40, "the drops' splashes show: %d pixels in %d of 12 pictures", splashed, frames);
}

// Rain on a bounded pool bends the view of the bed. Exchanging red for blue and blue for red requires the
// liquid surface to refract the underlying pattern. A white crown painted over the picture cannot do both.
QUENCH_TEST(renderer_water_rain_refracts_a_pool_bed) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings(Water::Medium);
    settings.waterCaustics = false;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment env;
    env.skyZenith = env.skyGround = env.skyHorizon = env.sunGlow = env.sunDisc = glm::vec3(0);
    env.skyAmbient = env.groundAmbient = glm::vec3(0);
    env.atmosphere = 0;
    scene.setEnvironment(env);
    const auto stripe = scene.addMesh(planeMesh({.027f, 1.4f}).desc());
    REQUIRE(stripe, "%s", stripe.error().c_str());
    const auto red = scene.addMaterial({.emissive = {1.4f, 0, 0}, .wetness = 0});
    const auto blue = scene.addMaterial({.emissive = {0, 0, 1.4f}, .wetness = 0});
    for (int i = -25; i <= 25; ++i) {
        scene.addInstance({.mesh = *stripe,
                           .material = i % 2 ? red : blue,
                           .transform = glm::translate(glm::mat4(1), glm::vec3(i * .054f, -.64f, 0))});
    }
    water::WaterDesc pool;
    pool.halfExtent = {1.4f, 1.4f};
    pool.sea.windSpeed = 0;
    pool.look.absorption = pool.look.scattering = glm::vec3(0);
    scene.setWater(pool);
    weather::Weather storm(weather::Settings{.coverage = 0, .cirrus = 0, .wind = {.speed = 0}});
    storm.addCell({.radius = 1000, .precipitation = 1, .drifts = false});
    storm.setTime(3200);
    scene.setWeather(storm);
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view{.view = glm::lookAt(glm::vec3(0, 1.25f, 0), glm::vec3(0), glm::vec3(0, 0, -1)),
              .fovY = .69f,
              .nearPlane = .05f,
              .time = 0.49};
    const auto dry = renderOnce(device, *renderer, scene, view, *target);
    settings.rain = Rain::High;
    renderer->setSettings(settings);
    int bent = 0, changed = 0;
    std::vector<Rgba8> previous;
    for (int frame = 0; frame < 7; ++frame) {
        view.time = .49 + .11 * frame;
        const auto wet = renderOnce(device, *renderer, scene, view, *target);
        if (frame >= 2) {
            for (std::size_t i = 0; i < wet.size(); ++i) {
                const int d = int(wet[i].r) - int(dry[i].r);
                const int b = int(wet[i].b) - int(dry[i].b);
                bent += std::abs(d) > 28 && std::abs(b) > 28 && d * b < 0;
                changed += std::abs(int(wet[i].r) - previous[i].r) > 28 && std::abs(int(wet[i].b) - previous[i].b) > 28;
            }
        }
        previous = wet;
    }
    std::printf("  bounded rain refraction: %d samples exchanged bed colours, %d changed across five intervals\n", bent,
                changed);
    CHECK(bent > 160, "rain displaces the bed's stripes at %d pixels across five frames", bent);
    CHECK(changed > 160, "the wave trains move at %d pixels across five frames", changed);
}

// A pool is a basin: its waves grow with the wind's run over it. In the lee of the wall the wind comes over, the bed's
// stripes show through the water nearly unbent; a metre or two before the far wall the waves bend them. A far wall that
// sends the waves back bends them more in front of it (its echo adds to the waves there); the wall the wind blows
// away from sends back next to nothing.
QUENCH_TEST(renderer_water_basin_is_calm_in_the_lee) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings(Water::High);
    settings.waterCaustics = false;
    settings.waterReflections = false;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment env;
    env.skyZenith = env.skyGround = env.skyHorizon = env.sunGlow = env.sunDisc = glm::vec3(0);
    env.skyAmbient = env.groundAmbient = glm::vec3(0);
    env.atmosphere = 0;
    scene.setEnvironment(env);
    // Red and blue stripes 10 cm wide along z, 0.6 m under the water, under the whole pool.
    const auto stripe = scene.addMesh(planeMesh({0.05f, 3.2f}).desc());
    REQUIRE(stripe, "%s", stripe.error().c_str());
    const auto red = scene.addMaterial({.emissive = {1.4f, 0, 0}, .wetness = 0});
    const auto blue = scene.addMaterial({.emissive = {0, 0, 1.4f}, .wetness = 0});
    for (int i = -64; i <= 64; ++i) {
        scene.addInstance({.mesh = *stripe,
                           .material = (i & 1) ? red : blue,
                           .transform = glm::translate(glm::mat4(1), glm::vec3(float(i) * 0.1f, -0.6f, 0.0f))});
    }
    water::WaterDesc pool;
    pool.halfExtent = {6.0f, 3.0f};
    pool.sea.windSpeed = 0.0f;
    pool.sea.windDirection = {1.0f, 0.0f};
    pool.sea.depth = 1.6f;
    pool.lee = 0.5f; // the wind comes down to the water half a metre past the coping
    pool.look.absorption = pool.look.scattering = glm::vec3(0);
    pool.look.foam = 0.0f;
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // Straight down from 3.34 m over x = -5 (the wall the wind comes over at x = -6) and x = +5 (the far wall at
    // +6): 2.4 m across, 2.5 cm a pixel, +x to the right.
    const auto viewOver = [](float x, double time) {
        return View{.view = glm::lookAt(glm::vec3(x, 3.34f, 0.0f), glm::vec3(x, 0.0f, 0.0f), glm::vec3(0, 0, -1)),
                    .fovY = 0.69f,
                    .nearPlane = 0.05f,
                    .time = time};
    };
    const auto column = [](float x, float centre) { return int((x - centre) / 2.4f * float(kSize) + 0.5f * kSize); };
    scene.setWater(pool);
    const auto stillUp = renderOnce(device, *renderer, scene, viewOver(-5.0f, 2.0), *target);
    const auto stillDown = renderOnce(device, *renderer, scene, viewOver(5.0f, 2.0), *target);
    // Pixels whose stripe colour the waves changed, in columns from world x a to b, over a few moments.
    const auto bent = [&](const std::vector<Rgba8>& still, float centre, float a, float b) {
        int count = 0;
        for (const double time : {2.0, 3.3, 5.9, 8.1}) {
            const auto now = renderOnce(device, *renderer, scene, viewOver(centre, time), *target);
            for (int y = 8; y < int(kSize) - 8; ++y)
                for (int x = std::max(column(a, centre), 0); x < std::min(column(b, centre), int(kSize)); ++x) {
                    const Rgba8 s = at(still, x, y), n = at(now, x, y);
                    count += std::abs(int(n.r) - int(s.r)) > 40 || std::abs(int(n.b) - int(s.b)) > 40;
                }
        }
        return count;
    };
    pool.sea.windSpeed = 13.5f;
    scene.setWater(pool);
    const int lee = bent(stillUp, -5.0f, -6.0f, -5.6f);
    const int far = bent(stillDown, 5.0f, 4.0f, 4.4f);
    const int farEdge = bent(stillDown, 5.0f, 5.2f, 6.0f);
    const int leeEdge = bent(stillUp, -5.0f, -6.0f, -5.2f);
    pool.wallReflection = 0.9f;
    scene.setWater(pool);
    const int farEdgeWalled = bent(stillDown, 5.0f, 5.2f, 6.0f);
    const int leeEdgeWalled = bent(stillUp, -5.0f, -6.0f, -5.2f);
    std::printf("  bent stripe pixels: %d in the lee of the wall the wind comes over (40 cm), %d 1.6 to 2 m before the "
                "far wall; in the 80 cm before the far wall %d open, %d with walls; after the near one %d, %d\n",
                lee, far, farEdge, farEdgeWalled, leeEdge, leeEdgeWalled);
    CHECK(far > 300, "the waves bend the bed's stripes before the far wall: %d pixels", far);
    CHECK(lee < far / 4, "calm water in the lee of the wall the wind comes over: %d pixels against %d", lee, far);
    CHECK(farEdgeWalled > farEdge + farEdge / 10, "a wall that sends the waves back bends more: %d against %d",
          farEdgeWalled, farEdge);
    CHECK(std::abs(leeEdgeWalled - leeEdge) <= std::max(leeEdge / 5, 20),
          "the wall the wind blows away from sends back next to nothing: %d against %d", leeEdgeWalled, leeEdge);
}

// A flat bed 10 cm under the level of a sea whose troughs go deeper than that: marked as the water's bed, the waves
// fade over it and the water covers all of it; unmarked, the bed stands dry in every trough. The bed map is drawn
// once, not every frame.
QUENCH_TEST(renderer_water_fades_its_waves_at_a_shore) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.05f, -1.0f, 0.05f))});
    Result<MeshId> plane = scene.addMesh(planeMesh(glm::vec2(60.0f)).desc());
    REQUIRE(plane, "%s", plane.error().c_str());
    const MaterialId pale = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .roughness = 1.0f});
    const InstanceId bed = scene.addInstance(
        {.mesh = *plane, .material = pale, .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.1f, 0.0f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 5.0f; // short waves: several of them in the picture
    desc.look.foam = 0.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // From 40 m above: 39 m of sea across.
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 40.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
                    .fovY = 0.9f,
                    .nearPlane = 0.1f,
                    .time = 12.5};
    const int pixels = int(kSize * kSize);

    // Unmarked: an endless deep sea as far as the water knows.
    const std::vector<Rgba8> open = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().water == Water::Low, "water drawn");
    CHECK(renderer->stats().waterBedInstances == 0 && renderer->stats().waterBedLayers == 0,
          "no bed map without a bed: %u instances, %u layers", renderer->stats().waterBedInstances,
          renderer->stats().waterBedLayers);
    const float height = renderer->stats().waterHeight;

    scene.setWaterBed(bed, true);
    const std::vector<Rgba8> shore = renderOnce(device, *renderer, scene, view, *target);
    const RenderStats first = renderer->stats();
    CHECK(first.waterBedInstances == 1 && first.waterBedLayers >= 1 && first.waterBedDraws >= 1,
          "the bed map: %u instances, %u layers, %u drawn", first.waterBedInstances, first.waterBedLayers,
          first.waterBedDraws);
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterBedDraws == 0 && renderer->stats().waterBedLayers == first.waterBedLayers,
          "the bed map is kept while nothing moves: %u drawn", renderer->stats().waterBedDraws);

    renderer->setSettings(plainSettings(Water::Off));
    const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, view, *target);
    // A pixel the water does not touch is the dry picture's, to the level.
    const int dryInTheOpen = pixels - changedPixels(open, dry, 0),
              dryAtTheShore = pixels - changedPixels(shore, dry, 0);
    std::printf("  waves of %.2f m over a bed 0.1 m deep: %d of %d pixels dry unmarked, %d with the bed map\n",
                double(height), dryInTheOpen, pixels, dryAtTheShore);
    CHECK(height > 0.3f, "the sea's troughs reach the bed: %.2f m", double(height));
    CHECK(dryInTheOpen > pixels / 10, "unmarked, the bed stands out of the troughs: %d pixels", dryInTheOpen);
    CHECK(dryAtTheShore < pixels / 100, "with the bed map the waves fade and the water covers it: %d pixels dry",
          dryAtTheShore);

    // The same fade for a game that asks: water::Waves::shoal.
    const water::Waves waves(desc.sea, {.cascades = 4, .resolution = 64});
    CHECK(waves.shoal(0.1f) < 0.1f && waves.shoal(40.0f) == 1.0f, "shoal %.3f at 0.1 m, %.3f at 40 m",
          double(waves.shoal(0.1f)), double(waves.shoal(40.0f)));
}

namespace {

// A field of one square, 192 m wide around the origin: `west` of the waves' height for x < 0, `east` of it for x > 0.
std::shared_ptr<const water::ShelterMaps> halvedSea(float west, float east) {
    auto maps = std::make_shared<water::ShelterMaps>();
    maps->resolution = 64;
    maps->count = 1;
    maps->places[0] = glm::vec4(0.0f, 0.0f, 1.0f / 192.0f, 0.0f);
    for (int z = 0; z < 64; ++z)
        for (int x = 0; x < 64; ++x)
            for (int c = 0; c < 4; ++c)
                maps->texels.push_back(
                    std::uint8_t(std::lround((x < 32 ? west : east) / QUENCH_WATER_SHELTER_TOP * 255.0f)));
    return maps;
}

} // namespace

// The sea behind a headland or a wall (docs/water.md, "Shelter"): a field leaves a quarter of the waves over one half
// of the picture. The water stands where water::Surface says it does, measured at a plate that the crests come over;
// a field of whole shares and an empty one change nothing; a field that comes in starts from the one before.
QUENCH_TEST(renderer_water_is_low_in_a_lee) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.05f, -1.0f, 0.05f))});
    Result<MeshId> plane = scene.addMesh(planeMesh(glm::vec2(60.0f)).desc());
    REQUIRE(plane, "%s", plane.error().c_str());
    constexpr float kPlate = 0.12f;
    scene.addInstance({.mesh = *plane,
                       .material = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .roughness = 1}),
                       .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, kPlate, 0.0f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 6.0f;
    desc.look.foam = 0.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 40.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
                    .fovY = 0.9f,
                    .nearPlane = 0.1f,
                    .time = 12.5};
    const std::vector<Rgba8> open = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterShelter == 0, "no field: %u squares", renderer->stats().waterShelter);

    water::ShelterField field{.maps = halvedSea(1.0f, 1.0f)};
    scene.setWaterShelter(field);
    const std::vector<Rgba8> whole = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterShelter == 1, "a field of one square: %u", renderer->stats().waterShelter);
    const int moved = changedPixels(open, whole, 2);

    field.maps = halvedSea(1.0f, 0.25f);
    scene.setWaterShelter(field);
    const std::vector<Rgba8> lee = renderOnce(device, *renderer, scene, view, *target);

    // A field that comes in: none of it at first, all of it at the end, and the old one's water until then.
    field.before = halvedSea(0.25f, 1.0f);
    field.shown = 0.0f;
    scene.setWaterShelter(field);
    const std::vector<Rgba8> start = renderOnce(device, *renderer, scene, view, *target);
    field.shown = 1.0f;
    scene.setWaterShelter(field);
    const std::vector<Rgba8> end = renderOnce(device, *renderer, scene, view, *target);
    field = {.maps = halvedSea(0.25f, 1.0f)};
    scene.setWaterShelter(field);
    const std::vector<Rgba8> other = renderOnce(device, *renderer, scene, view, *target);
    CHECK(changedPixels(start, other, 1) == 0, "the field before, at first: %d pixels differ",
          changedPixels(start, other, 1));
    CHECK(changedPixels(end, lee, 1) == 0, "the new field at the end: %d pixels differ", changedPixels(end, lee, 1));

    scene.setWaterShelter({});
    const std::vector<Rgba8> again = renderOnce(device, *renderer, scene, view, *target);
    CHECK(changedPixels(again, open, 0) == 0, "without a field the sea as it was, to the bit: %d pixels differ",
          changedPixels(again, open, 0));
    renderer->setSettings(plainSettings(Water::Off));
    const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, view, *target);

    // Where the water stands over the plate, in the picture and by the surface a game asks.
    const water::Waves waves(desc.sea, {.cascades = 4, .resolution = 64});
    water::Surface surface;
    surface.evaluate(waves, view.time, 4, 64);
    const auto agreement = [&](const std::vector<Rgba8>& picture, const water::ShelterField& with, int& wetWest,
                               int& wetEast) {
        surface.setShelter(with);
        int same = 0;
        wetWest = wetEast = 0;
        const float reach = (40.0f - kPlate) * std::tan(0.45f);
        for (int y = 0; y < int(kSize); ++y)
            for (int x = 0; x < int(kSize); ++x) {
                const Rgba8 a = at(picture, x, y), b = at(dry, x, y);
                const bool wet = a.r != b.r || a.g != b.g || a.b != b.b;
                const glm::vec2 xz = ((glm::vec2(float(x), float(y)) + 0.5f) / float(kSize) * 2.0f - 1.0f) * reach;
                same += wet == (surface.height(xz) > kPlate) ? 1 : 0;
                if (wet) ++(x < int(kSize) / 2 ? wetWest : wetEast);
            }
        return double(same) / double(kSize * kSize);
    };
    int west, east, leeWest, leeEast;
    const double openSame = agreement(open, {}, west, east);
    const double leeSame = agreement(lee, {.maps = halvedSea(1.0f, 0.25f)}, leeWest, leeEast);
    const double wrong = agreement(lee, {}, leeWest, leeEast);
    std::printf(
        "  over a plate %.2f m high: %d and %d pixels of water, in the lee %d and %d; with the CPU's surface "
        "%.1f %% alike in the open, %.1f %% in the lee, %.1f %% without its field; whole shares move %d pixels\n",
        double(kPlate), west, east, leeWest, leeEast, openSame * 100.0, leeSame * 100.0, wrong * 100.0, moved);
    CHECK(west > 300 && east > 300, "the crests come over the plate: %d and %d pixels", west, east);
    CHECK(moved < int(kSize * kSize) / 100, "whole shares leave the sea as it is: %d pixels moved", moved);
    CHECK(leeEast < east / 10 && leeWest > west * 9 / 10, "low waves on the lee's side only: %d of %d, %d of %d",
          leeEast, east, leeWest, west);
    // What is left are the pixels that the edge of a crest crosses.
    CHECK(openSame > 0.94 && leeSame > 0.96 && wrong < leeSame - 0.08,
          "the picture's water stands where the game's does: %.3f, %.3f, without the field %.3f", openSame, leeSame,
          wrong);
}

// Every level has the same waves to cross: from the height of a mast the crests of a gale's chop that come over a plate
// are the ones water::Surface has, at Low nearly as many as at Medium (with half its modes and cells only half of
// them).
QUENCH_TEST(renderer_water_low_keeps_the_waves) {
    QUENCH_GPU_DEVICE(device);
    if (!device.caps().computeShaders) QUENCH_SKIP("no compute shaders: 64 modes at every level");
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.05f, -1.0f, 0.05f))});
    Result<MeshId> plane = scene.addMesh(planeMesh(glm::vec2(200.0f)).desc());
    REQUIRE(plane, "%s", plane.error().c_str());
    water::WaterDesc desc;
    desc.sea.windSpeed = 14.0f;
    desc.sea.fetch = 20000.0f;
    desc.sea.swellHeight = 0.0f;
    desc.look.foam = 0.0f;
    const water::Waves waves(desc.sea, {.cascades = 4, .resolution = 256});
    const float plate = 0.3f * waves.significantHeight();
    scene.addInstance({.mesh = *plane,
                       .material = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .roughness = 1}),
                       .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, plate, 0.0f))});
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    constexpr float kHeight = 60.0f;
    const View view{.view = glm::lookAt(glm::vec3(0.0f, kHeight, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
                    .fovY = 1.5f,
                    .nearPlane = 0.1f,
                    .time = 21.0};
    renderer->setSettings(plainSettings(Water::Off));
    const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, view, *target);

    water::Surface surface;
    surface.evaluate(waves, view.time, 4, 256);
    struct Seen {
        int crests = 0;    // pixels where the water stands over the plate
        double same = 0.0; // the share of the picture that agrees with the surface about it
    };
    int expected = 0;
    const auto look = [&](Water level) {
        renderer->setSettings(plainSettings(level));
        const std::vector<Rgba8> picture = renderOnce(device, *renderer, scene, view, *target);
        CHECK(renderer->stats().water == level, "water drawn at level %d", int(level));
        Seen seen;
        int same = 0;
        expected = 0;
        const float reach = (kHeight - plate) * std::tan(0.75f);
        for (int y = 0; y < int(kSize); ++y)
            for (int x = 0; x < int(kSize); ++x) {
                const Rgba8 a = at(picture, x, y), b = at(dry, x, y);
                const bool wet = a.r != b.r || a.g != b.g || a.b != b.b;
                const glm::vec2 xz = ((glm::vec2(float(x), float(y)) + 0.5f) / float(kSize) * 2.0f - 1.0f) * reach;
                const bool over = surface.height(xz) > plate;
                seen.crests += wet ? 1 : 0;
                expected += over ? 1 : 0;
                same += wet == over ? 1 : 0;
            }
        seen.same = double(same) / double(kSize * kSize);
        return seen;
    };
    const Seen low = look(Water::Low), medium = look(Water::Medium), high = look(Water::High);
    std::printf("  waves of %.2f m, a plate at %.2f m: %d pixels of crests, at Low %d (%.1f %% alike), at Medium %d "
                "(%.1f %%), at High %d (%.1f %%)\n",
                double(waves.significantHeight()), double(plate), expected, low.crests, low.same * 100.0, medium.crests,
                medium.same * 100.0, high.crests, high.same * 100.0);
    CHECK(expected > 400, "the crests come over the plate: %d pixels", expected);
    // The cells take a little off the tops of the crests, the more the larger they are.
    CHECK(high.crests > expected * 4 / 5, "High has the waves: %d pixels of %d", high.crests, expected);
    CHECK(low.crests > medium.crests * 88 / 100, "Low has those of Medium: %d pixels of %d", low.crests, medium.crests);
    CHECK(low.same > medium.same - 0.01, "in the same places: %.3f, at Medium %.3f", low.same, medium.same);
}

// The field paints the water for who looks at it (ShelterField::paint): red for the open sea, blue for none of it.
QUENCH_TEST(renderer_water_paints_its_shelter) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(3.0f),
                    .direction = glm::normalize(glm::vec3(0.05f, -1.0f, 0.05f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 5.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 60.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
                    .fovY = 0.9f,
                    .nearPlane = 0.1f,
                    .time = 3.0};
    scene.setWaterShelter({.maps = halvedSea(1.0f, 0.0f), .paint = 1});
    const std::vector<Rgba8> painted = renderOnce(device, *renderer, scene, view, *target);
    const glm::vec3 west = meanAround(painted, 16, 48), east = meanAround(painted, 80, 48);
    CHECK(west.r > 2.0f * west.b && east.b > 2.0f * east.r, "open %.0f %.0f %.0f, still %.0f %.0f %.0f", double(west.r),
          double(west.g), double(west.b), double(east.r), double(east.g), double(east.b));
}

// The rays meet the same lee: the path tracer's sea is calm where the field says so.
QUENCH_TEST(renderer_path_tracer_water_in_a_lee) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings(Water::Medium);
    settings.pathTracer = true;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!renderer->effects().pathTracer) QUENCH_SKIP("no ray tracing: no path tracer");
    Scene scene(device);
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(3.0f),
                    .direction = glm::normalize(glm::vec3(0.4f, -0.8f, 0.2f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 9.0f;
    desc.look.foam = 0.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 9.0f, 30.0f), glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0, 1, 0)),
                    .fovY = 0.8f,
                    .nearPlane = 0.1f,
                    .time = 5.0};
    // How much the water's brightness changes from pixel to pixel: columns near the middle mix both halves.
    const auto rough = [&](const std::vector<Rgba8>& picture, int from, int to) {
        double sum = 0.0, squares = 0.0;
        int count = 0;
        for (int y = int(kSize) / 2; y < int(kSize); ++y)
            for (int x = from; x < to; ++x) {
                const double d = double(at(picture, x, y).g) - double(at(picture, x - 1, y).g);
                sum += d, squares += d * d, ++count;
            }
        return std::sqrt(squares / count - sum * sum / (double(count) * count));
    };
    scene.setWaterShelter({.maps = halvedSea(1.0f, 0.05f)});
    std::vector<Rgba8> picture;
    for (int i = 0; i < 96; ++i) picture = renderOnce(device, *renderer, scene, view, *target);
    const double open = rough(picture, 2, 40), lee = rough(picture, 56, 94);
    std::printf("  by paths: %.2f levels from pixel to pixel in the open, %.2f in the lee\n", open, lee);
    CHECK(lee < 0.5 * open, "calm in the lee: %.2f against %.2f", lee, open);
}

// A shelf 2 m under the level of a storm's sea (28 m/s, a swell of 4.5 m): the bed takes the long waves, which so
// little water cannot carry, and leaves the short ones the wind raises on the spot (docs/water.md, "Shores"). The
// water over the shelf is not still: from one moment to the next a good part of the picture changes, and the bed
// stays under water. (With every cascade faded as the first one, as until 0.21.0, a tenth of the waves is left and
// the shelf's water is nearly a mirror.)
QUENCH_TEST(renderer_water_keeps_its_short_waves_over_a_shelf) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.3f, -1.0f, 0.2f))});
    Result<MeshId> plane = scene.addMesh(planeMesh(glm::vec2(60.0f)).desc());
    REQUIRE(plane, "%s", plane.error().c_str());
    const MaterialId pale = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .roughness = 1.0f});
    const InstanceId bed = scene.addInstance(
        {.mesh = *plane, .material = pale, .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -2.0f, 0.0f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 28.0f;
    desc.sea.swellHeight = 4.5f;
    desc.sea.swellPeriod = 15.0f;
    desc.look.foam = 0.0f;
    scene.setWater(desc);
    scene.setWaterBed(bed, true);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // From 40 m above: 39 m of sea across, at two moments 0.4 s apart.
    View view{.view = glm::lookAt(glm::vec3(0.0f, 40.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
              .fovY = 0.9f,
              .nearPlane = 0.1f,
              .time = 12.5};
    const int pixels = int(kSize * kSize);
    const std::vector<Rgba8> first = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().water == Water::Low && renderer->stats().waterBedLayers >= 1, "water over a marked bed");
    const float height = renderer->stats().waterHeight;
    view.time = 12.9;
    const std::vector<Rgba8> second = renderOnce(device, *renderer, scene, view, *target);
    const int moved = changedPixels(first, second, 8);

    renderer->setSettings(plainSettings(Water::Off));
    const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, view, *target);
    const int uncovered = pixels - changedPixels(second, dry, 0);

    const water::Waves waves(desc.sea, {.cascades = 4, .resolution = 64});
    const water::BandShares left = waves.shoals(2.0f);
    std::printf(
        "  a sea of %.2f m over a shelf 2 m deep: %.3f %.3f %.3f %.3f of its cascades' waves are left; %d of %d "
        "pixels change by more than 8 levels in 0.4 s, %d are dry\n",
        double(height), double(left[0]), double(left[1]), double(left[2]), double(left[3]), moved, pixels, uncovered);
    CHECK(height > 4.0f, "a storm: %.2f m", double(height));
    CHECK(left[0] < 0.15f && left[3] == 1.0f, "the long waves go, the short ones stay: %.3f, %.3f", double(left[0]),
          double(left[3]));
    CHECK(moved > pixels / 5, "the water over the shelf moves: %d of %d pixels changed", moved, pixels);
    CHECK(uncovered < pixels / 100, "and covers the shelf: %d pixels dry", uncovered);
}

// A dark beach that rises out of the sea at 6 cm a metre, seen from above over one turn of the washes: the sea's
// waves end at the waterline and run up the beach in washes (docs/water.md, "Shores"). The foam at the water's edge
// is the lightest thing in the picture: the edge comes well over the level, is not the same height all along the
// shore, moves up and down the beach and stays under the reach of the washes; a wash's foam comes up the beach with
// its front, row after row, not over the whole of it at once; the ground the washes have left is darker than dry;
// above the reach nothing changes.
QUENCH_TEST(renderer_water_washes_up_a_shore) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    // A low sun from the side: its mirror image in the water does not reach a camera that looks down.
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(3.0f),
                    .direction = glm::normalize(glm::vec3(0.7f, -0.5f, 0.2f))});
    Result<MeshId> plane = scene.addMesh(planeMesh(glm::vec2(80.0f)).desc());
    REQUIRE(plane, "%s", plane.error().c_str());
    const MaterialId dark = scene.addMaterial({.baseColor = glm::vec4(0.25f, 0.25f, 0.25f, 1.0f), .roughness = 1.0f});
    // The beach: y = kSlope * z, land toward +z.
    const float kSlope = 0.06f;
    scene.addInstance({.mesh = *plane,
                       .material = dark,
                       .transform = glm::rotate(glm::mat4(1.0f), -std::atan(kSlope), glm::vec3(1.0f, 0.0f, 0.0f)),
                       .waterBed = true});
    water::WaterDesc desc;
    desc.sea.windSpeed = 7.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // From 26 m above the waterline: 25 m across, the sea at the top of the picture (-z), the land at the bottom.
    const float kHeight = 26.0f, kFov = 0.9f;
    View view{.view = glm::lookAt(glm::vec3(0.0f, kHeight, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
              .fovY = kFov,
              .nearPlane = 0.1f,
              .time = 20.0};
    const int size = int(kSize);
    // The ground's height at a row of the picture (m over the level).
    const float metresAPixel = 2.0f * kHeight * std::tan(kFov * 0.5f) / float(size);
    const auto groundAtRow = [&](int row) { return kSlope * (float(row) + 0.5f - 0.5f * float(size)) * metresAPixel; };
    const float pixel = kSlope * metresAPixel;

    // One turn of the washes (a wash every peak period of the sea, within what looks like one), in 64 steps.
    const water::Waves waves(desc.sea, {.cascades = 4, .resolution = 64});
    const double turn = double(std::clamp(waves.peakPeriod(), 3.0f, 9.0f));
    constexpr int kSteps = 64;
    std::vector<std::vector<Rgba8>> frames;
    for (int step = 0; step <= kSteps; ++step) {
        view.time = 20.0 + turn * double(step) / double(kSteps);
        frames.push_back(renderOnce(device, *renderer, scene, view, *target));
    }
    const RenderStats stats = renderer->stats();
    const float reach = stats.waterWash;
    CHECK(stats.waterBedLayers >= 1, "the bed map: %u layers", stats.waterBedLayers);
    CHECK(reach >= 0.06f && reach <= 0.45f, "the washes' reach: %.3f m", double(reach));
    renderer->setSettings(plainSettings(Water::Off));
    const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, view, *target);
    const int ground = at(dry, size / 2, size - 4).g;
    const auto foam = [&](const std::vector<Rgba8>& picture, int x, int y) {
        return at(picture, x, y).g > ground + 40;
    };

    // The water's edge in a column: the row nearest the land with foam on it, where a wash carries foam at its
    // edge at the moment (-1 where none does: between two washes the foam nearest the land is the surf's, out in
    // the water).
    const auto edgeRow = [&](const std::vector<Rgba8>& picture, int x) {
        for (int y = size - 1; y >= 0; --y)
            if (foam(picture, x, y)) return groundAtRow(y) > -2.0f * pixel ? y : -1;
        return -1;
    };
    // Over the turn, per column: how high the edge comes, how far it moves, and the largest share of the rows a
    // wash's foam reaches that it comes to within the same step (a 64th of the turn).
    float highest = -1e9f, top = 0.0f, moved = 0.0f, atOnce = 0.0f, atOnceMean = 0.0f;
    int columns = 0, counted = 0;
    for (int x = 2; x < size - 2; ++x) {
        int high = -1, low = size;
        for (const std::vector<Rgba8>& frame : frames) {
            const int row = edgeRow(frame, x);
            if (row < 0) continue;
            high = std::max(high, row);
            low = std::min(low, row);
        }
        if (high < 0) continue;
        ++columns;
        highest = std::max(highest, groundAtRow(high));
        top += groundAtRow(high);
        moved += float(high - low);
        // When a wash's foam comes to each row of this column over the level: the step in which the row lightens
        // the most. Rows that it comes to in the same step, as a share of the rows it reaches.
        int arrivals[kSteps] = {};
        int reached = 0;
        for (int y = 0; y < size; ++y) {
            if (groundAtRow(y) <= 0.0f) continue;
            int lightest = 0, rise = 0, when = 0;
            for (int step = 0; step <= kSteps; ++step) {
                const int now = at(frames[std::size_t(step)], x, y).g;
                lightest = std::max(lightest, now);
                if (step > 0 && now - int(at(frames[std::size_t(step) - 1], x, y).g) > rise) {
                    rise = now - int(at(frames[std::size_t(step) - 1], x, y).g);
                    when = step - 1;
                }
            }
            if (lightest <= ground + 40) continue;
            ++reached;
            ++arrivals[when];
        }
        if (reached >= 6) {
            const float share = float(*std::max_element(arrivals, arrivals + kSteps)) / float(reached);
            atOnce = std::max(atOnce, share);
            atOnceMean += share;
            ++counted;
        }
    }
    REQUIRE(columns > size / 3, "foam at the water's edge in %d columns", columns);
    REQUIRE(counted > size / 4, "a wash's foam reaches 6 rows and more in %d columns", counted);
    top /= float(columns);
    moved /= float(columns);
    atOnceMean /= float(counted);
    // In one picture the edge is not the beach's contour: the one with foam at the edge in the most columns.
    float lowestNow = 1e9f, highestNow = -1e9f;
    int most = 0;
    for (const std::vector<Rgba8>& frame : frames) {
        float low = 1e9f, high = -1e9f;
        int with = 0;
        for (int x = 2; x < size - 2; ++x) {
            const int row = edgeRow(frame, x);
            if (row < 0) continue;
            ++with;
            low = std::min(low, groundAtRow(row));
            high = std::max(high, groundAtRow(row));
        }
        if (with > most) {
            most = with;
            lowestNow = low;
            highestNow = high;
        }
    }
    // Wet ground: darker than dry, on the land side of the water's edge. Untouched: the rows above the reach.
    const std::vector<Rgba8>& first = frames.front();
    int wet = 0, changedAbove = 0;
    for (int y = 0; y < size; ++y)
        for (int x = 2; x < size - 2; ++x) {
            const float h = groundAtRow(y);
            const Rgba8 now = at(first, x, y), was = at(dry, x, y);
            if (y > edgeRow(first, x) && h > 0.0f && now.g < was.g - 6) ++wet;
            if (h > reach + 0.03f && (now.r != was.r || now.g != was.g || now.b != was.b)) ++changedAbove;
        }
    std::printf("  reach %.3f m, a turn %.2f s; the water's edge in %d columns comes %.3f m over the level on average, "
                "%.3f at most, and moves %.1f rows; in one picture %.3f to %.3f m; of the rows a wash's foam reaches "
                "it comes to %.2f in the same step at most, %.2f on average (%d columns); %d wet pixels, %d changed "
                "above the reach\n",
                double(reach), turn, columns, double(top), double(highest), double(moved), double(lowestNow),
                double(highestNow), double(atOnce), double(atOnceMean), counted, wet, changedAbove);
    CHECK(highest < reach + 2.0f * pixel, "the water's edge stays under the reach: up to %.3f m of %.3f",
          double(highest), double(reach));
    CHECK(top > 0.2f * reach, "the washes come well over the level: %.3f m of %.3f", double(top), double(reach));
    CHECK(highestNow - lowestNow > 2.5f * pixel, "the edge is not the beach's contour: %.3f to %.3f m",
          double(lowestNow), double(highestNow));
    CHECK(moved > 4.0f, "the edge moves up and down the beach: %.1f rows in a turn", double(moved));
    CHECK(atOnceMean < 0.3f && atOnce < 0.5f,
          "a wash's foam comes up the beach with its front, not at once: to %.2f of its rows in one step, %.2f on "
          "average",
          double(atOnce), double(atOnceMean));
    CHECK(wet > 30, "the ground the washes left is darker than dry: %d pixels", wet);
    CHECK(changedAbove == 0, "nothing changes above the reach: %d pixels", changedAbove);

    // From above a dense fog bank the same wet strip must vanish along with the dry beach.
    Environment fog = sunOnly();
    fog.fogDensity = 1.0f;
    // More than 90 scale heights above the bank, like a plane at 675 m over sea mist.
    fog.fogBaseHeight = 2.0f;
    fog.fogFalloff = 4.0f;
    fog.fogColor = glm::vec3(0.15f, 0.22f, 0.31f);
    scene.setEnvironment(fog);
    const auto obscured = renderOnce(device, *renderer, scene, view, *target);
    renderer->setSettings(plainSettings(Water::Low));
    const auto washed = renderOnce(device, *renderer, scene, view, *target);
    const int outlined = changedPixels(obscured, washed, 3);
    CHECK(outlined == 0, "wet shoreline visible through opaque fog: %d pixels", outlined);
}

// A lit red box over still water under a black sky: at Medium its mirror image lies in the water under it; with the
// reflections off, and at Low, the water mirrors the sky only.
QUENCH_TEST(renderer_water_mirrors_what_stands_over_it) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    // The sun behind the viewer, on the box's near face.
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(3.0f),
                    .direction = glm::normalize(glm::vec3(0.1f, -0.4f, -0.9f))});
    Result<MeshId> box = scene.addMesh(boxMesh(glm::vec3(1.5f, 1.0f, 0.5f)).desc());
    REQUIRE(box, "%s", box.error().c_str());
    const MaterialId red = scene.addMaterial({.baseColor = glm::vec4(0.9f, 0.05f, 0.05f, 1.0f), .roughness = 0.9f});
    scene.addInstance(
        {.mesh = *box, .material = red, .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.6f, -9.0f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 1.5f, 0.0f), glm::vec3(0.0f, 0.0f, -9.0f), glm::vec3(0, 1, 0)),
                    .fovY = 0.9f,
                    .nearPlane = 0.1f,
                    .time = 3.0};
    const auto isRed = [](Rgba8 c) { return c.r > 24 && c.r > 2 * c.g && c.r > 2 * c.b; };
    // The box's lowest row in the picture, then the red pixels under it: its image in the water.
    const auto count = [&](const std::vector<Rgba8>& pixels, const std::vector<Rgba8>& dry) {
        int lowest = 0;
        for (int y = 0; y < int(kSize); ++y)
            for (int x = 0; x < int(kSize); ++x)
                if (isRed(at(dry, x, y))) lowest = std::max(lowest, y);
        int mirrored = 0;
        for (int y = lowest + 1; y < int(kSize); ++y)
            for (int x = 0; x < int(kSize); ++x)
                if (isRed(at(pixels, x, y))) ++mirrored;
        return mirrored;
    };

    const std::vector<Rgba8> mirror = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().water == Water::Medium && renderer->stats().waterReflectionSteps == 12,
          "water %d with %u reflection steps", int(renderer->stats().water), renderer->stats().waterReflectionSteps);
    RenderSettings plain = plainSettings(Water::Medium);
    plain.waterReflectionFilter = true;
    renderer->setSettings(plain);
    const auto filtered = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterReflectionSteps == 12, "filter keeps the Medium march");
    plain.waterReflections = false;
    renderer->setSettings(plain);
    const std::vector<Rgba8> skyOnly = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterReflectionSteps == 0, "reflections off: %u steps",
          renderer->stats().waterReflectionSteps);
    renderer->setSettings(plainSettings(Water::Low));
    const std::vector<Rgba8> low = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterReflectionSteps == 0, "none at Low: %u steps", renderer->stats().waterReflectionSteps);
    renderer->setSettings(plainSettings(Water::Off));
    const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, view, *target);

    int boxPixels = 0;
    for (const Rgba8& c : dry)
        if (isRed(c)) ++boxPixels;
    const int inMirror = count(mirror, dry), inSky = count(skyOnly, dry), inLow = count(low, dry);
    std::printf("  the box: %d pixels; red in the water under it: %d mirrored, %d with reflections off, %d at Low\n",
                boxPixels, inMirror, inSky, inLow);
    CHECK(boxPixels > 150, "the box is in the picture: %d pixels", boxPixels);
    const int inFiltered = count(filtered, dry);
    CHECK(inFiltered > boxPixels / 4, "filtered reflection: %d pixels", inFiltered);
    CHECK(inMirror > boxPixels / 4, "the box's image lies in the water: %d pixels", inMirror);
    CHECK(inSky == 0 && inLow == 0, "no image without the march: %d and %d pixels", inSky, inLow);

    // Isolate the red image under the box. Short ripples must no longer alternate between sky and
    // hull at single pixels, but filtering the image away entirely would also reduce its variation.
    desc.sea.windSpeed = 4.f;
    scene.setWater(desc);
    int firstRow = 0;
    for (int y = 0; y < int(kSize); ++y)
        for (int x = 0; x < int(kSize); ++x)
            if (isRed(at(dry, x, y))) firstRow = y + 1;
    struct Image {
        int area = 0;
        int variation = 0;
        int interior = 0;
        int ripple = 0;
    };
    const auto image = [&](bool filter) {
        auto waves = plainSettings(Water::High);
        waves.waterReflectionFilter = filter;
        renderer->setSettings(waves);
        const auto frame = renderOnce(device, *renderer, scene, view, *target);
        Image result;
        for (int y = firstRow; y < int(kSize); ++y) {
            int before = 0;
            for (int x = 0; x < int(kSize); ++x) {
                const auto c = at(frame, x, y);
                const int redLight = std::max(0, int(c.r) - int(std::max(c.g, c.b)));
                result.area += redLight;
                result.variation += std::abs(redLight - before);
                // Exclude the silhouette. Even a perfectly flat patch can have a very wavy outline.
                if (redLight > 24 && before > 24) {
                    result.interior += redLight + before;
                    result.ripple += std::abs(redLight - before);
                }
                before = redLight;
            }
        }
        return result;
    };
    const auto raw = image(false);
    const auto smooth = image(true);
    std::printf("  red area %d -> %d, horizontal roughness %d -> %d\n", raw.area, smooth.area, raw.variation,
                smooth.variation);
    // Compare contrast inside the red patch at equal brightness. Over-filtering the normal
    // flattened this detail even when the area and the edge variation both looked plausible.
    const auto contrast = [](const Image& i) { return double(i.ripple) / std::max(1, i.interior); };
    CHECK(contrast(raw) > 0.0 && contrast(smooth) > contrast(raw) * (2.0 / 3.0),
          "ripples inside the image: %.4f -> %.4f", contrast(raw), contrast(smooth));
    CHECK(raw.area > 0 && smooth.area > raw.area / 2, "the image survives filtering");
    CHECK(smooth.variation < raw.variation, "fewer isolated hits on wind waves");
}

// A red face above the top edge of the frame. Only a world-space reflection can see it.
QUENCH_TEST(renderer_water_reflects_offscreen_geometry) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings(Water::Medium);
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    auto box = scene.addMesh(boxMesh({1.2f, .8f, .5f}).desc());
    REQUIRE(box, "%s", box.error().c_str());
    MaterialDesc red{};
    red.emissive = glm::vec3(3.f, 0.f, 0.f);
    scene.addInstance({.mesh = *box,
                       .material = scene.addMaterial(red),
                       .transform = glm::translate(glm::mat4(1.f), glm::vec3(0.f, 2.5f, -9.f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.f;
    scene.setWater(desc);
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view{.view = glm::lookAt(glm::vec3(0.f, 1.5f, 0.f), glm::vec3(0.f, -2.5f, -9.f), glm::vec3(0, 1, 0)),
              .fovY = .52f,
              .nearPlane = .1f,
              .time = 3.0};
    const auto reds = [&] {
        renderer->setSettings(settings);
        const auto image = renderOnce(device, *renderer, scene, view, *target);
        return int(std::count_if(image.begin(), image.end(),
                                 [](Rgba8 c) { return c.r > 36 && c.r > 2 * c.g && c.r > 2 * c.b; }));
    };
    const int screen = reds();
    CHECK(screen == 0 && !renderer->stats().waterReflectionsTraced, "screen only: %d", screen);
    settings.waterReflectionFilter = true;
    CHECK(reds() == 0, "a filtered miss keeps the sky");
    settings.waterRayReflections = true;
    const int waves = reds();
    const bool traced = renderer->effects().waterRayReflections;
    CHECK(traced == device.caps().rayTracing, "native ray lighting when available");
    CHECK(renderer->stats().waterReflectionsTraced == traced, "water reflection pass");
    CHECK(traced ? waves > 100 : waves == 0, "red pixels on the sea: %d", waves);
    desc.halfExtent = glm::vec2(12.f);
    scene.setWater(desc);
    const int pool = reds();
    std::printf("  red pixels: SSR %d, hybrid sea %d, hybrid basin %d\n", screen, waves, pool);
    CHECK(traced ? pool > 100 : pool == 0, "red pixels in the basin: %d", pool);
    settings.waterReflectionFilter = false;
    CHECK(reds() == pool, "the open sea filter leaves bounded water alone");
    settings.waterReflectionFilter = true;
    settings.waterReflections = false;
    CHECK(reds() == 0 && !renderer->stats().waterReflectionsTraced, "master switch");
    settings.waterReflections = true;
    settings.water = Water::Low;
    CHECK(reds() == 0 && !renderer->stats().waterReflectionsTraced, "low water");
}

// A lamp over calm water at night, its light ending short of the water that mirrors it: the reflection of the scene
// shows the lamp's glowing globe (red) while the lamp draws no image, and only the lamp's own image (green) when it
// does (LightDesc::highlightRange): the reflection passes the globe.
QUENCH_TEST(renderer_water_shows_a_lamp_as_its_image) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment e;
    e.skyAmbient = e.groundAmbient = glm::vec3(0.0f);
    e.skyZenith = e.skyHorizon = e.skyGround = e.sunGlow = e.sunDisc = glm::vec3(0.0f);
    e.atmosphere = 0.0f;
    scene.setEnvironment(e);
    Result<MeshId> box = scene.addMesh(boxMesh(glm::vec3(0.3f)).desc());
    REQUIRE(box, "%s", box.error().c_str());
    scene.addInstance({.mesh = *box,
                       .material = scene.addMaterial(
                           {.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), .emissive = glm::vec3(4.0f, 0.0f, 0.0f)}),
                       .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.5f, -9.0f))});
    LightDesc lamp{.type = LightType::Point,
                   .color = glm::vec3(0.0f, 1.0f, 0.0f),
                   .intensity = 8.0f,
                   .position = glm::vec3(0.0f, 1.5f, -9.0f),
                   .range = 2.0f,
                   .castsShadows = false,
                   .sourceRadius = 0.3f};
    const LightId light = scene.addLight(lamp);
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 1.5f, 0.0f), glm::vec3(0.0f, 0.0f, -9.0f), glm::vec3(0, 1, 0)),
                    .fovY = 0.9f,
                    .nearPlane = 0.1f,
                    .time = 3.0};
    // Red and green pixels below the globe's lowest row: what the water shows.
    struct Seen {
        int red = 0, green = 0;
    };
    const auto inWater = [&](const std::vector<Rgba8>& pixels) {
        int lowest = 0;
        for (int y = 0; y < int(kSize); ++y)
            for (int x = 0; x < int(kSize); ++x) {
                const Rgba8 c = at(pixels, x, y);
                if (y < int(kSize) / 2 && c.r > 60 && c.r > 2 * c.g) lowest = std::max(lowest, y);
            }
        Seen seen;
        for (int y = lowest + 3; y < int(kSize); ++y)
            for (int x = 0; x < int(kSize); ++x) {
                const Rgba8 c = at(pixels, x, y);
                if (c.r > 24 && c.r > 2 * c.g && c.r > 2 * c.b) ++seen.red;
                if (c.g > 24 && c.g > 2 * c.r && c.g > 2 * c.b) ++seen.green;
            }
        return seen;
    };
    const Seen globe = inWater(renderOnce(device, *renderer, scene, view, *target));
    lamp.highlightRange = 20.0f;
    scene.setLight(light, lamp);
    const Seen image = inWater(renderOnce(device, *renderer, scene, view, *target));
    std::printf("  in the water: the globe %d red and %d green pixels, with the lamp's image %d red and %d green\n",
                globe.red, globe.green, image.red, image.green);
    CHECK(globe.red > 3 && globe.green == 0, "the globe's red in the water, no lamp: %d red, %d green", globe.red,
          globe.green);
    CHECK(image.green > 3 && image.red == 0, "the lamp's green alone: %d red, %d green", image.red, image.green);
}

// A pale bed under two metres of a sea with waves, seen from above under a high sun and a black sky: with caustics the
// sun's light on the bed is gathered into bright lines with darker water between them.
QUENCH_TEST(renderer_water_gathers_the_sun_on_the_bed) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.05f, -1.0f, 0.05f))});
    Result<MeshId> plane = scene.addMesh(planeMesh(glm::vec2(40.0f)).desc());
    REQUIRE(plane, "%s", plane.error().c_str());
    const MaterialId pale = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .roughness = 1.0f});
    scene.addInstance({.mesh = *plane,
                       .material = pale,
                       .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -2.0f, 0.0f)),
                       .waterBed = true});
    water::WaterDesc desc;
    desc.sea.windSpeed = 5.0f;
    desc.look.foam = 0.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 9.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
                    .fovY = 0.7f,
                    .nearPlane = 0.1f,
                    .time = 8.0};
    // The spread of the green over the picture: its mean and its standard deviation.
    const auto spread = [](const std::vector<Rgba8>& pixels) {
        double sum = 0.0, squares = 0.0;
        for (const Rgba8& c : pixels) {
            sum += double(c.g);
            squares += double(c.g) * double(c.g);
        }
        const double mean = sum / double(pixels.size());
        return glm::dvec2(mean, std::sqrt(std::max(squares / double(pixels.size()) - mean * mean, 0.0)));
    };

    const std::vector<Rgba8> with = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterCaustics, "caustics drawn at Medium");
    RenderSettings plain = plainSettings(Water::Medium);
    plain.waterCaustics = false;
    renderer->setSettings(plain);
    const std::vector<Rgba8> without = renderOnce(device, *renderer, scene, view, *target);
    CHECK(!renderer->stats().waterCaustics, "caustics off");
    renderer->setSettings(plainSettings(Water::Low));
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(!renderer->stats().waterCaustics, "none at Low");

    const glm::dvec2 lit = spread(with), even = spread(without);
    std::printf("  the bed's green: %.1f +- %.1f with caustics, %.1f +- %.1f without\n", lit.x, lit.y, even.x, even.y);
    CHECK(lit.y > 1.5 * even.y + 2.0, "caustics pattern the bed: a spread of %.1f against %.1f", lit.y, even.y);
    CHECK(std::abs(lit.x - even.x) < 0.25 * even.x, "and keep its light on the whole: %.1f against %.1f", lit.x,
          even.x);
}

// The sun's light that a sea reflects falls on the shaded side of a wall over it, with MaterialDesc::waterLight and
// caustics on. A wall whose water lies in the shade of a roof has none.
QUENCH_TEST(renderer_water_lights_a_wall) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings(Water::Medium);
    settings.shadowCascades = 2;
    settings.shadowMapSize = 512;
    settings.shadowDistance = 60.0f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // Looking at the wall's side away from the sun, from over the water.
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 1.5f, 8.0f), glm::vec3(0.0f, 1.5f, 0.0f), glm::vec3(0, 1, 0)),
                    .fovY = 0.35f,
                    .nearPlane = 0.1f,
                    .time = 8.0};
    const auto wall = [&](bool waterLight, bool caustics, bool roof) -> std::vector<Rgba8> {
        settings.waterCaustics = caustics;
        renderer->setSettings(settings);
        Scene scene(device);
        scene.setEnvironment(sunOnly());
        // From behind the wall over its edge: the visible side is in the shade, the water in front of it in the sun.
        scene.addLight({.type = LightType::Directional,
                        .color = glm::vec3(8.0f),
                        .direction = glm::normalize(glm::vec3(1.0f, -0.8f, 0.12f))});
        const Result<MeshId> panel = scene.addMesh(boxMesh(glm::vec3(1.6f, 3.0f, 0.1f)).desc());
        const Result<MeshId> cover = scene.addMesh(boxMesh(glm::vec3(30.0f, 0.1f, 30.0f)).desc());
        if (!panel || !cover) return {};
        const MaterialId paint = scene.addMaterial(
            {.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .roughness = 1.0f, .waterLight = waterLight});
        scene.addInstance({.mesh = *panel, .material = paint, .transform = glm::translate(glm::mat4(1), {0, 1.5f, 0})});
        if (roof) {
            scene.addInstance(
                {.mesh = *cover, .material = paint, .transform = glm::translate(glm::mat4(1), {0, 9, 0})});
        }
        water::WaterDesc desc;
        desc.sea.windSpeed = 4.0f;
        desc.look.foam = 0.0f;
        scene.setWater(desc);
        return renderOnce(device, *renderer, scene, view, *target);
    };
    const auto light = [](const std::vector<Rgba8>& pixels) { return meanAround(pixels, 48, 52, 14).g; };
    const auto first = wall(true, true, false);
    REQUIRE(!first.empty(), "the wall's meshes were not made");
    const float lit = light(first), plain = light(wall(false, true, false)), off = light(wall(true, false, false)),
                shaded = light(wall(true, true, true));
    std::printf(
        "  the wall's shaded side: %.1f with the water's light, %.1f without, %.1f without caustics, %.1f under a "
        "roof\n",
        double(lit), double(plain), double(off), double(shaded));
    CHECK(lit > plain + 8.0f, "the water lights the wall: %.1f against %.1f", double(lit), double(plain));
    CHECK(std::abs(off - plain) < 1.0f && std::abs(shaded - plain) < 2.0f,
          "off %.1f and in the shade %.1f as plain %.1f", double(off), double(shaded), double(plain));
}

// The same light with traced sun shadows, which have no map to ask: the screen's probes know whether a place sees the
// water. It falls on the outside of an open hull and not on what stands in the hull.
QUENCH_TEST(renderer_water_light_stays_out_of_a_hull) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings(Water::Medium);
    settings.shadowCascades = 2;
    settings.shadowMapSize = 512;
    settings.shadowDistance = 60.0f;
    settings.sunShadows = SunShadows::RayTraced;
    settings.indirectLight = IndirectLight::Gather;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().indirectLight != IndirectLight::Gather) QUENCH_SKIP("requires ray tracing");
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // Both look along -x at a side that faces the sun: the hull's outside and the inside of its far wall.
    const auto eye = [](glm::vec3 from, glm::vec3 to) {
        return View{.view = glm::lookAt(from, to, glm::vec3(0, 1, 0)), .fovY = 0.2f, .nearPlane = 0.1f, .time = 8.0};
    };
    const std::array<View, 2> views{eye({9.0f, 1.0f, 0.0f}, {1.5f, 0.8f, 0.0f}),
                                    eye({6.0f, 3.2f, 0.0f}, {-1.45f, 0.8f, 0.0f})};
    const auto look = [&](bool waterLight, const View& view) -> float {
        Scene scene(device);
        scene.setEnvironment(sunOnly());
        scene.addLight({.type = LightType::Directional,
                        .color = glm::vec3(2.0f),
                        .direction = glm::normalize(glm::vec3(-1.0f, -0.36f, 0.0f))});
        const MaterialId paint = scene.addMaterial(
            {.baseColor = glm::vec4(0.6f, 0.6f, 0.6f, 1.0f), .roughness = 1.0f, .waterLight = waterLight});
        const auto part = [&](glm::vec3 half, glm::vec3 at) {
            const Result<MeshId> mesh = scene.addMesh(boxMesh(half).desc());
            if (mesh)
                scene.addInstance({.mesh = *mesh, .material = paint, .transform = glm::translate(glm::mat4(1), at)});
        };
        for (const float side : {-1.0f, 1.0f}) {
            part({0.05f, 0.75f, 1.5f}, {side * 1.5f, 0.45f, 0.0f});
            part({1.5f, 0.75f, 0.05f}, {0.0f, 0.45f, side * 1.5f});
        }
        part({1.5f, 0.05f, 1.5f}, {0.0f, 0.1f, 0.0f});
        water::WaterDesc desc;
        desc.sea.windSpeed = 4.0f;
        desc.look.foam = 0.0f;
        scene.setWater(desc);
        std::vector<Rgba8> pixels;
        for (int frame = 0; frame < 20; ++frame) pixels = renderOnce(device, *renderer, scene, view, *target);
        return meanAround(pixels, 48, 48, 14).g;
    };
    std::array<float, 2> gained{};
    for (std::size_t i = 0; i < 2; ++i) gained[i] = look(true, views[i]) - look(false, views[i]);
    std::printf("  the water's light: %+.1f on the hull's outside, %+.1f in it\n", double(gained[0]),
                double(gained[1]));
    CHECK(gained[0] > 8.0f, "the water lights the hull: %.1f", double(gained[0]));
    CHECK(std::abs(gained[1]) < 1.0f, "and nothing in it: %.1f", double(gained[1]));
}

// A polished plate in the trough of a high sea, all of it more than half a metre under the sea's level and clear of the
// water around it. Its rays end in the waves: the glowing floor under the sea does not show in it.
QUENCH_TEST(renderer_mirrors_meet_the_waves) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings(Water::Medium);
    settings.reflections = Reflections::RayTraced;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().reflections != Reflections::RayTraced) QUENCH_SKIP("requires ray tracing");
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    water::WaterDesc desc;
    desc.sea.windSpeed = 20.0f;
    desc.look.foam = 0.0f;
    desc.look.absorption = glm::vec3(4.0f); // nothing shows through it straight either
    constexpr double kTime = 21.5;
    const water::Waves waves(desc.sea, {.cascades = 4, .resolution = 64});
    water::Surface surface;
    surface.evaluate(waves, kTime, 4, 64);
    glm::vec2 trough(0.0f);
    float lowest = 0.0f;
    for (float z = -40.0f; z <= 40.0f; z += 1.0f)
        for (float x = -40.0f; x <= 40.0f; x += 1.0f)
            if (const float h = surface.height({x, z}); h < lowest) {
                lowest = h;
                trough = {x, z};
            }
    REQUIRE(lowest < -1.6f, "a deep trough: %.2f m", double(lowest));
    const glm::vec3 middle(trough.x, lowest + 0.65f, trough.y);
    const View view{.view = glm::lookAt(middle + glm::vec3(0.0f, 1.5f, 2.6f), middle, glm::vec3(0, 1, 0)),
                    .fovY = 0.2f,
                    .nearPlane = 0.1f,
                    .time = kTime};
    const auto look = [&](bool sea) -> glm::vec3 {
        Scene scene(device);
        scene.addLight({.type = LightType::Directional,
                        .color = glm::vec3(2.0f),
                        .direction = glm::normalize(glm::vec3(0.3f, -0.8f, -0.4f))});
        const auto part = [&](glm::vec3 half, glm::vec3 at, const MaterialDesc& paint) {
            const Result<MeshId> mesh = scene.addMesh(boxMesh(half).desc());
            if (mesh)
                scene.addInstance({.mesh = *mesh,
                                   .material = scene.addMaterial(paint),
                                   .transform = glm::translate(glm::mat4(1), at)});
        };
        part({1.2f, 0.3f, 0.03f}, middle, {.baseColor = glm::vec4(0.95f), .roughness = 0.03f, .metallic = 1.0f});
        part({40.0f, 0.1f, 40.0f}, {trough.x, lowest - 4.0f, trough.y},
             {.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), .emissive = glm::vec3(3.0f, 0.0f, 0.0f)});
        if (sea) scene.setWater(desc);
        std::vector<Rgba8> pixels;
        for (int frame = 0; frame < 8; ++frame) pixels = renderOnce(device, *renderer, scene, view, *target);
        return meanAround(pixels, 48, 48, 12);
    };
    const glm::vec3 dry = look(false), wet = look(true);
    std::printf("  a trough of %.2f m; the plate without a sea %.0f %.0f %.0f, in it %.0f %.0f %.0f\n", double(lowest),
                double(dry.r), double(dry.g), double(dry.b), double(wet.r), double(wet.g), double(wet.b));
    CHECK(dry.r > dry.g + 80.0f, "the floor shows in the plate without a sea");
    CHECK(wet.r < wet.g + 6.0f, "and not through the waves: %.1f %.1f", double(wet.r), double(wet.g));
}

// A board near the camera hides where a dark wall meets the sea (as a wing hides the foot of a shore): the water under
// the board still shows the wall, as dark as the water beside it, and not the sky.
QUENCH_TEST(renderer_water_shows_what_stands_behind_a_near_board) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings(Water::Medium);
    settings.waterReflectionFilter = true;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    water::WaterDesc desc;
    desc.sea.windSpeed = 2.0f;
    desc.look.foam = 0.0f;
    scene.setWater(desc);
    const auto block = [&](glm::vec3 half, glm::vec3 at, float shade) {
        const Result<MeshId> mesh = scene.addMesh(boxMesh(half).desc());
        REQUIRE(mesh, "%s", mesh.error().c_str());
        scene.addInstance(
            {.mesh = *mesh,
             .material = scene.addMaterial({.baseColor = glm::vec4(shade, shade, shade, 1.0f), .roughness = 1.0f}),
             .transform = glm::translate(glm::mat4(1), at)});
    };
    block({400.0f, 30.0f, 2.0f}, {0.0f, 10.0f, -150.0f}, 0.02f);
    block({10.0f, 0.45f, 0.1f}, {10.0f, 2.95f, 0.0f}, 0.5f); // over the right half of the picture
    const View view{.view = glm::lookAt(glm::vec3(0, 3, 10), glm::vec3(0, 3, 0), glm::vec3(0, 1, 0)),
                    .fovY = 0.9f,
                    .nearPlane = 0.1f,
                    .time = 3.0};
    const std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, view, *target);
    float beside = 0.0f, under = 0.0f;
    for (int y = 58; y < 70; ++y)
        for (int x = 8; x < 40; ++x) {
            const Rgba8 l = at(pixels, x, y), r = at(pixels, int(kSize) - 1 - x, y);
            beside += float(l.r + l.g + l.b), under += float(r.r + r.g + r.b);
        }
    std::printf("  the water beside the board %.1f, under it %.1f\n", double(beside / 384.0f), double(under / 384.0f));
    CHECK(under < 1.15f * beside && under > 0.85f * beside, "as dark under the board: %.2f times",
          double(under / beside));
}

// A mirror that sends the look straight down onto a calm sea, through a long lens: over many pixels the ray meets the
// water at a right angle, but for the rounding of its numbers. Each of them shows water.
QUENCH_TEST(renderer_mirrors_look_straight_down_on_water) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings(Water::Medium);
    settings.reflections = Reflections::RayTraced;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().reflections != Reflections::RayTraced) QUENCH_SKIP("requires ray tracing");
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    desc.look.foam = 0.0f;
    scene.setWater(desc);
    const Result<MeshId> plate = scene.addMesh(boxMesh({0.5f, 0.5f, 0.02f}).desc());
    REQUIRE(plate, "%s", plate.error().c_str());
    const glm::vec3 middle(0.0f, 5.0f, 0.0f);
    scene.addInstance(
        {.mesh = *plate,
         .material = scene.addMaterial(
             {.baseColor = glm::vec4(0.95f, 0.95f, 0.95f, 1.0f), .roughness = 0.02f, .metallic = 1.0f}),
         .transform = glm::rotate(glm::translate(glm::mat4(1), middle), glm::radians(45.0f), glm::vec3(1, 0, 0))});
    int black = 0, seen = 0;
    float mean = 0.0f;
    // Around the right angle, which the few bits of the stored normals put a little off the middle.
    for (int k = 0; k < 9; ++k) {
        const glm::vec3 eye(0.0002f * float(k % 3 - 1), 5.0f + 0.0002f * float(k / 3 - 1), 3.0f);
        const View view{
            .view = glm::lookAt(eye, middle, glm::vec3(0, 1, 0)), .fovY = 0.002f, .nearPlane = 0.1f, .time = 1.0};
        for (const Rgba8& p : renderOnce(device, *renderer, scene, view, *target)) {
            black += p.r + p.g + p.b < 3;
            mean += float(p.r + p.g + p.b);
            ++seen;
        }
    }
    mean /= float(seen);
    std::printf("  %d of %d pixels black, mean %.1f\n", black, seen, double(mean));
    CHECK(mean > 20.0f, "the water shows in the mirror: %.1f", double(mean));
    CHECK(black == 0, "%d pixels without a number", black);
}

// Behind the transom of a hull at speed the drawn water lies as low as its edge: a plate two hands' breadths under the
// sea stands clear of it there. Slow water closes at once.
QUENCH_TEST(renderer_water_opens_behind_a_transom) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    constexpr float kHalf = 2.4f, kDepth = 0.3f;
    // From 12 m straight above: the picture is 8.8 m of water across, +x to the right.
    const float perMetre = float(kSize) / 8.76f;
    const auto pixel = [&](float metres) { return int(kSize) / 2 + int(std::lround(metres * perMetre)); };
    struct Seen {
        glm::vec3 plate;
        float middle, side, ahead, astern;
        float red() const { return plate.r - plate.g; }
    };
    const auto pass = [&](float speed, float depth) -> Seen {
        Scene scene(device);
        scene.setEnvironment(sunOnly());
        scene.addLight({.type = LightType::Directional,
                        .color = glm::vec3(2.4f),
                        .direction = glm::normalize(glm::vec3(0.05f, -1.0f, 0.05f))});
        water::WaterDesc desc;
        desc.sea.windSpeed = 0.0f;
        desc.look.absorption = glm::vec3(30.0f); // a hand's breadth of it hides what lies under it
        scene.setWater(desc);
        const MaterialId paint =
            scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.05f, 0.05f, 1.0f), .roughness = 1.0f});
        const Result<MeshId> plate = scene.addMesh(boxMesh({0.35f, 0.02f, 0.35f}).desc());
        // The transom ends over x = 1 m; the plate is half a metre behind it, its top 21 cm under the sea.
        if (plate)
            scene.addInstance({.mesh = *plate,
                               .material = paint,
                               .transform = glm::translate(glm::mat4(1), glm::vec3(0.5f, -0.23f, 0.0f))});
        const WakeId wake = scene.addWake({.halfLength = kHalf, .halfWidth = 1.1f, .draft = 0.25f, .planing = 1.0f});
        View view{.view = glm::lookAt(glm::vec3(0.0f, 12.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
                  .fovY = 0.7f,
                  .nearPlane = 0.1f,
                  .time = 1.0};
        constexpr int frames = 45;
        const float tick = 1.0f / 60.0f;
        std::vector<Rgba8> pixels;
        for (int frame = 0; frame <= frames; ++frame) {
            view.time += double(tick);
            const float stern = 1.0f - speed * tick * float(frames - frame);
            scene.setWake(wake, glm::vec3(stern + kHalf, 0.0f, 0.0f), glm::vec2(1.0f, 0.0f), speed);
            scene.setWakeTransom(wake, {.edge = {stern, 0.0f}, .halfWidth = 1.1f, .depth = depth});
            pixels = renderOnce(device, *renderer, scene, view, *target);
        }
        const int middle = int(kSize) / 2;
        return {meanAround(pixels, pixel(0.5f), middle, 2), scene.wakeHollow({0.5f, 0.0f}),
                scene.wakeHollow({0.5f, 1.2f}), scene.wakeHollow({2.0f, 0.0f}), scene.wakeHollow({-7.0f, 0.0f})};
    };
    const Seen fast = pass(12.0f, kDepth), wet = pass(12.0f, 0.0f), slow = pass(2.0f, kDepth);
    std::printf(
        "  a plate 21 cm under the sea, red over green: %.0f behind a dry transom, %.0f without, %.0f at 2 m/s; "
        "hollow %.3f m\n",
        double(fast.red()), double(wet.red()), double(slow.red()), double(fast.middle));
    CHECK(fast.middle > 0.85f * kDepth && fast.middle <= kDepth, "the hollow is as deep as the edge: %.3f m",
          double(fast.middle));
    CHECK(fast.side == 0.0f && fast.ahead == 0.0f && fast.astern == 0.0f, "and lies behind the transom only");
    CHECK(wet.middle == 0.0f && slow.middle == 0.0f, "none for a wet transom: %.3f and %.3f", double(wet.middle),
          double(slow.middle));
    CHECK(fast.red() > 60.0f, "the plate stands out of the hollow");
    // Without a dry edge the hull still presses a trough into the water, but not one as deep.
    CHECK(wet.red() < 0.3f * fast.red() && slow.red() < 20.0f, "the sea covers it elsewhere");
}

// A red plate just under a calm sea is a height gauge. Only a crest can cover it, even with foam disabled. The hollow
// behind a dry transom closes into one ridge over the track. The ridge parts into two crests, which run on outwards
// after their source is gone.
QUENCH_TEST(renderer_stern_waves_travel_after_the_hull_leaves) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.05f, -1.0f, 0.05f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    desc.look.absorption = glm::vec3(60.0f);
    desc.look.foam = 0.0f;
    scene.setWater(desc);
    const MaterialId red = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.025f, 0.025f, 1.0f), .roughness = 1.0f});
    const auto plate = scene.addMesh(boxMesh({8.0f, 0.01f, 20.0f}).desc());
    REQUIRE(plate, "%s", plate.error().c_str());
    scene.addInstance(
        {.mesh = *plate, .material = red, .transform = glm::translate(glm::mat4(1), glm::vec3(0.0f, -0.02f, 0.0f))});
    View view{.view = glm::lookAt(glm::vec3(0.0f, 16.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
              .fovY = 0.7f,
              .nearPlane = 0.1f,
              .time = 1.0};
    const auto still = renderOnce(device, *renderer, scene, view, *target);
    const WakeId id =
        scene.addWake({.halfLength = 3.0f, .halfWidth = 1.2f, .draft = 0.0f, .foam = 0.0f, .planing = 1.0f});
    std::vector<Rgba8> fresh, released;
    for (int i = 0; i <= 60; ++i) {
        view.time += 1.0 / 30.0;
        const float stern = 5.0f - 8.0f / 30.0f * float(60 - i);
        scene.setWakeWithLoads(id, {stern + 3.0f, 0, 0}, {1, 0}, 8.0f, 0.0f, glm::vec2(1.0f));
        scene.setWakeTransom(id, {.edge = {stern, 0.0f}, .halfWidth = 1.2f, .depth = 0.5f});
        fresh = renderOnce(device, *renderer, scene, view, *target);
    }
    scene.removeWake(id);
    for (int i = 0; i < 6; ++i) {
        view.time += 1.0 / 30.0;
        released = renderOnce(device, *renderer, scene, view, *target);
    }
    REQUIRE(still.size() == kSize * kSize && fresh.size() == still.size() && released.size() == still.size(),
            "stern captures");
    const int mid = int(kSize / 2);
    // The picture is 11.7 m of water across, the transom ends 5 m right of its middle.
    const auto astern = [&](float metres) { return mid + int(std::lround((5.0f - metres) * float(kSize) / 11.68f)); };
    const auto covered = [&](const std::vector<Rgba8>& image, int x, int off) {
        return int(at(image, x, mid + off).r) + 60 < int(at(still, x, mid + off).r);
    };
    // How much of a patch over the track stands high.
    const auto wet = [&](int station, int off) {
        int count = 0;
        for (int x = station - 3; x <= station + 3; ++x)
            for (int y = off - 1; y <= off + 1; ++y)
                if (covered(fresh, x, y)) ++count;
        return count;
    };
    const int hollow = wet(astern(1.5f), 0), ridge = wet(astern(4.8f), 0);
    std::printf("  over the track 1.5 m and 4.8 m behind the transom: %d and %d of 21\n", hollow, ridge);
    CHECK(hollow < 5 && ridge > 12, "a hollow, then a ridge where its sides meet");
    for (int side : {-1, 1}) {
        // The outer edge of the crest on this side, averaged over a strip of two metres of the track, where the ridge
        // has parted.
        const auto front = [&](const std::vector<Rgba8>& image, int first) {
            int count = 0, sum = 0;
            for (int x = first; x < first + 16; ++x)
                for (int off = mid - 3; off >= 9; --off) {
                    if (covered(image, x, side * off)) {
                        sum += off;
                        ++count;
                        break;
                    }
                }
            return count > 12 ? float(sum) / float(count) : 0.0f;
        };
        const float a = front(fresh, astern(10.4f)), b = front(released, astern(10.4f));
        std::printf("  side %d, the crest's outer edge %.1f px off the track, 0.2 s later %.1f\n", side, double(a),
                    double(b));
        CHECK(a > 10.0f && a < 34.0f, "a crest beside the track");
        CHECK(b > a + 2.0f && b < a + 13.0f, "it travels outwards after the hull has gone");
    }
}

// Behind a boat of 6 m at 4.8 m/s the hollow closes within a metre and a half and leaves waves of a hand's breadth. A
// red plate 15 cm under the calm sea shows wherever the water falls close to it: farther than five metres astern on
// nothing of the kind may be left.
QUENCH_TEST(renderer_slow_boats_dig_no_ditch) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.05f, -1.0f, 0.05f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    desc.look.absorption = glm::vec3(60.0f);
    desc.look.foam = 0.0f;
    scene.setWater(desc);
    const MaterialId red = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.025f, 0.025f, 1.0f), .roughness = 1.0f});
    const auto plate = scene.addMesh(boxMesh({20.0f, 0.01f, 20.0f}).desc());
    REQUIRE(plate, "%s", plate.error().c_str());
    scene.addInstance(
        {.mesh = *plate, .material = red, .transform = glm::translate(glm::mat4(1), glm::vec3(0.0f, -0.16f, 0.0f))});
    // 17.5 m of water across. The transom ends 5 m right of the middle.
    View view{.view = glm::lookAt(glm::vec3(0.0f, 24.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
              .fovY = 0.7f,
              .nearPlane = 0.1f,
              .time = 1.0};
    const WakeId id = scene.addWake({.halfLength = 2.9f, .halfWidth = 1.12f, .draft = 0.2f, .planing = 1.0f});
    std::vector<Rgba8> image;
    for (int i = 0; i <= 150; ++i) {
        view.time += 1.0 / 30.0;
        const float stern = 5.0f - 0.16f * float(150 - i);
        scene.setWakeWithLoads(id, {stern + 2.9f, 0, 0}, {1, 0}, 4.8f, 0.0f, glm::vec2(1.0f));
        scene.setWakeTransom(id, {.edge = {stern, 0.0f}, .halfWidth = 1.12f, .depth = 0.3f});
        image = renderOnce(device, *renderer, scene, view, *target);
    }
    REQUIRE(image.size() == kSize * kSize, "a capture");
    const float perMetre = float(kSize) / 17.52f;
    int near = 0, far = 0;
    for (int y = 0; y < int(kSize); ++y)
        for (int x = 0; x < int(kSize); ++x) {
            const float astern = 5.0f - (float(x) + 0.5f - 0.5f * float(kSize)) / perMetre;
            const bool bare = int(at(image, x, y).r) > int(at(image, x, y).g) + 25;
            if (astern > 0.0f && astern < 5.0f) near += bare;
            if (astern >= 5.0f) far += bare;
        }
    std::printf("  water more than 15 cm down: %d pixels right behind the transom, %d farther astern\n", near, far);
    CHECK(far == 0, "no ditch on the track: %d pixels", far);
}

// The track of a fast boat stays white, then pale, for hundreds of metres, far beyond the map of its waves. Thirteen
// metres to the side of it the sea is hardly changed.
QUENCH_TEST(renderer_fast_boats_leave_a_long_track) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.6f, -1.0f, 0.4f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    scene.setWater(desc);
    // The camera stays over the start of the run, 29 m of water across.
    View view{.view = glm::lookAt(glm::vec3(0.0f, 40.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
              .fovY = 0.7f,
              .nearPlane = 0.1f,
              .time = 1.0};
    const auto still = renderOnce(device, *renderer, scene, view, *target);
    const WakeId id =
        scene.addWake({.halfLength = 3.0f, .halfWidth = 1.2f, .draft = 0.25f, .foam = 1.0f, .planing = 1.0f});
    std::vector<Rgba8> image;
    const int middle = int(kSize) / 2;
    const auto pale = [&](int off) {
        const glm::vec3 now = meanAround(image, middle, middle + off, 3),
                        then = meanAround(still, middle, middle + off, 3);
        return now.g - then.g;
    };
    float gone = 0.0f;
    for (float way : {60.0f, 150.0f, 250.0f}) {
        for (; gone <= way; gone += 0.6f) {
            view.time += 1.0 / 30.0;
            scene.setWake(id, {gone - 20.0f, 0, 0}, {1, 0}, 18.0f);
            image = renderOnce(device, *renderer, scene, view, *target);
        }
        std::printf("  the track %.0f m astern is %.1f levels brighter than the sea, the sea beside it %.1f\n",
                    double(way - 20.0f), double(pale(0)), double(pale(44)));
        CHECK(pale(0) > 10.0f, "%.0f m astern the track still shows: %.1f", double(way - 20.0f), double(pale(0)));
        CHECK(std::abs(pale(44)) < 0.2f * pale(0), "and it is a band: %.1f beside it", double(pale(44)));
    }
}

// A body that moves across still water leaves foam behind it and none ahead; at rest it leaves the water alone, and
// there is no wake map without a moving body in reach or with the wakes off.
QUENCH_TEST(renderer_water_keeps_a_wake_behind_a_body) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.05f, -1.0f, 0.05f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // From 30 m straight above: the picture is 21.9 m of water across, +x to the right.
    View view{.view = glm::lookAt(glm::vec3(0.0f, 30.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
              .fovY = 0.7f,
              .nearPlane = 0.1f,
              .time = 1.0};
    const float perMetre = float(kSize) / 21.9f;
    const auto column = [&](float x) { return int(kSize) / 2 + int(std::lround(x * perMetre)); };
    const int middle = int(kSize) / 2;

    const std::vector<Rgba8> still = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterWakes == 0 && !renderer->stats().waterWakeMap, "no wake map without a body");

    // A body far outside the map's reach makes none either.
    const WakeId wake = scene.addWake({.halfLength = 2.4f, .halfWidth = 0.8f, .draft = 0.25f});
    scene.setWake(wake, glm::vec3(600.0f, 0.0f, 0.0f), glm::vec2(1.0f, 0.0f), 4.0f);
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterWakes == 0 && !renderer->stats().waterWakeMap, "none for a body 600 m away");

    // Three seconds at 4 m/s along +x, from 8 m left of the middle to 4 m right of it.
    const double tick = 1.0 / 30.0;
    std::uint32_t steps = 0, stamped = 0;
    std::vector<Rgba8> under;
    for (int frame = 0; frame <= 90; ++frame) {
        view.time += tick;
        scene.setWake(wake, glm::vec3(-8.0f + 4.0f * float(frame * tick), 0.0f, 0.0f), glm::vec2(1.0f, 0.0f), 4.0f);
        under = renderOnce(device, *renderer, scene, view, *target);
        steps += renderer->stats().waterWakeSteps;
        stamped += renderer->stats().waterWakes;
    }
    CHECK(renderer->stats().waterWakeMap, "the surface reads the wake map");
    CHECK(stamped == 91, "the body wrote into the map every frame: %u of 91", stamped);
    CHECK(steps >= 170 && steps <= 190, "the map was stepped at 60 Hz: %u steps in 3 s", steps);
    std::printf("  the wake map: %u steps in 91 frames of 1/30 s\n", steps);
    // The body's middle is 4 m right of the picture's now, its bow at 6.4 m.
    const glm::vec3 behind = meanAround(under, column(-3.0f), middle, 3),
                    ahead = meanAround(under, column(9.4f), middle, 3),
                    before = meanAround(still, column(-3.0f), middle, 3),
                    beforeAhead = meanAround(still, column(9.4f), middle, 3);
    std::printf("  4.6 m behind the stern %.0f %.0f %.0f (still water %.0f %.0f %.0f), 3 m ahead of the bow %.0f %.0f "
                "%.0f (still %.0f %.0f %.0f)\n",
                double(behind.r), double(behind.g), double(behind.b), double(before.r), double(before.g),
                double(before.b), double(ahead.r), double(ahead.g), double(ahead.b), double(beforeAhead.r),
                double(beforeAhead.g), double(beforeAhead.b));
    CHECK(behind.g > before.g + 20.0f && behind.r > before.r + 20.0f, "foam lies behind the body: %.0f %.0f %.0f",
          double(behind.r), double(behind.g), double(behind.b));
    CHECK(glm::distance(ahead, beforeAhead) < 4.0f, "the water ahead of it is untouched: %.0f %.0f %.0f",
          double(ahead.r), double(ahead.g), double(ahead.b));

    // At rest it writes nothing; the map lives on and its foam fades.
    scene.setWake(wake, glm::vec3(4.0f, 0.0f, 0.0f), glm::vec2(1.0f, 0.0f), 0.0f);
    view.time += tick;
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterWakes == 0 && renderer->stats().waterWakeMap, "at rest: %u bodies, the map %d",
          renderer->stats().waterWakes, int(renderer->stats().waterWakeMap));

    // Push the existing track across +z. One step moves it just 1/15 of a low-quality texel.
    // The hull stays at rest and the source is off for the whole crossing.
    desc.current.velocity = {0, 2};
    scene.setWater(desc);
    for (int frame = 0; frame < 45; ++frame) {
        view.time += tick;
        under = renderOnce(device, *renderer, scene, view, *target);
    }
    // Clear of the sun's image in the middle of the picture, which the last of the waves throw about.
    const auto patch = [&](float z) { return meanAround(under, column(-5.0f), column(z), 2).r; };
    const float carried = patch(3), original = patch(0);
    std::printf("  after 1.5 s of cross-current, red at 3 m %.1f, at 0 m %.1f\n", double(carried), double(original));
    CHECK(carried > original + 12 && carried > patch(-3) + 12, "foam moved with the water");
    desc.current.affectsWakes = false;
    scene.setWater(desc);
    for (int frame = 0; frame < 45; ++frame) {
        view.time += tick;
        under = renderOnce(device, *renderer, scene, view, *target);
    }
    CHECK(patch(3) > patch(6) + 8, "disabling drift leaves the track in place");
    desc.current = {};
    scene.setWater(desc);

    // With the wakes off the water is still again.
    RenderSettings plain = plainSettings(Water::Low);
    plain.waterWakes = false;
    renderer->setSettings(plain);
    view.time += tick;
    const std::vector<Rgba8> off = renderOnce(device, *renderer, scene, view, *target);
    CHECK(!renderer->stats().waterWakeMap && renderer->stats().waterWakes == 0, "wakes off");
    CHECK(glm::distance(meanAround(off, column(-3.0f), middle, 3), before) < 4.0f, "and no foam in the picture");
    scene.removeWake(wake);
    CHECK(!scene.contains(wake), "the wake is gone");

    // A planing hull throws two arms of foam clear of the stern wash, even with
    // whitecaps suppressed. Compare the same trip at the same speed.
    plain.waterWakes = true;
    renderer->setSettings(plain);
    desc.look.whitecaps = 0.0f;
    scene.setWater(desc);
    const auto trip = [&](float planing, bool hits = false) {
        const auto id =
            scene.addWake({.halfLength = 2.4f, .halfWidth = 1.0f, .draft = 0.2f, .foam = 2.0f, .planing = planing});
        view.time += 2.0;
        std::vector<Rgba8> image;
        for (int frame = 0; frame <= 60; ++frame) {
            view.time += tick;
            const float x = -10.0f + float(frame) * 0.25f;
            if (hits) {
                // The port chine hits first, then the starboard one five metres on.
                // Both have lifted clear by the last frame.
                const glm::vec2 loads(std::abs(x + 4.5f) < 0.6f ? 1.3f : 0.0f, std::abs(x - 0.5f) < 0.6f ? 1.3f : 0.0f);
                scene.setWakeWithLoads(id, {x, 0, 0}, {1, 0}, 7.5f, 0.0f, loads);
            } else {
                scene.setWake(id, {x, 0, 0}, {1, 0}, 7.5f);
            }
            image = renderOnce(device, *renderer, scene, view, *target);
        }
        scene.removeWake(id);
        return image;
    };
    const auto idle = trip(0), fast = trip(1), marks = trip(1, true);
    REQUIRE(idle.size() == kSize * kSize && fast.size() == idle.size() && marks.size() == idle.size(), "wake captures");
    for (int side : {-1, 1}) {
        int added = 0;
        for (int x = column(-5); x < column(3); ++x)
            for (int y = 10; y < 23; ++y)
                added += int(at(fast, x, middle + side * y).r) > int(at(idle, x, middle + side * y).r) + 20;
        CHECK(added > 20, "planing hull, side %d: %d extra pixels of foam", side, added);
        const auto flecks = [&](float station) {
            int white = 0;
            for (int x = column(station - 1.75f); x <= column(station + 1.75f); ++x)
                for (int y = 10; y <= 27; ++y)
                    white += int(at(marks, x, middle + side * y).r) > int(at(still, x, middle + side * y).r) + 35;
            return white;
        };
        const int first = flecks(-4.5f), second = flecks(0.5f);
        std::printf("  side %d, first and second impact: %d %d flecks\n", side, first, second);
        CHECK((side < 0 ? first - second : second - first) > 25, "each hit leaves a separate mark on its own side");
    }
}

// The waves of a hull break into foam where it goes fast for its length. A boat of 6.6 m at 1.8 m/s (a sailing boat at
// three and a half knots) leaves none, at 5 m/s its waves are white. These hulls churn up nothing themselves.
// One blow on still water: foam in the ellipse, a ring that runs out of it, and still water far away. It needs no body.
QUENCH_TEST(renderer_water_takes_a_strike) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    // Its image lies 4.5 m from the middle of the picture. The first wave to come by breaks it up.
                    .direction = glm::normalize(glm::vec3(0.0f, -1.0f, -0.15f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view{.view = glm::lookAt(glm::vec3(0.0f, 30.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
              .fovY = 0.7f,
              .nearPlane = 0.1f,
              .time = 1.0};
    const float perMetre = float(kSize) / 21.9f;
    const auto at = [&](float metres) { return int(kSize) / 2 + int(std::lround(metres * perMetre)); };
    const std::vector<Rgba8> still = renderOnce(device, *renderer, scene, view, *target);
    CHECK(!renderer->stats().waterWakeMap && renderer->stats().waterStrikes == 0, "no map before the blow");

    scene.strikeWater({.position = {600, 0}, .halfLength = 2, .halfWidth = 2});
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().waterStrikes == 0, "a blow 600 m away is left out");

    scene.strikeWater(
        {.position = {0, 0}, .along = {1, 0}, .halfLength = 3, .halfWidth = 1, .depth = .4f, .foam = .9f});
    std::uint32_t struck = 0;
    std::vector<Rgba8> image;
    // The change of the picture against the still water, along a line across the ellipse.
    const auto moved = [&](float from, float to) {
        float most = 0.0f;
        for (float z = from; z <= to; z += 0.1f)
            most =
                std::max(most, glm::distance(meanAround(image, at(0), at(z), 1), meanAround(still, at(0), at(z), 1)));
        return most;
    };
    float early = 0.0f, late = 0.0f;
    // The white water comes up over its 0.35 s: no patch of it stands there from one picture to the next.
    const float dark = meanAround(still, at(0), at(0), 4).r;
    float foam = 0.0f, leap = 0.0f;
    for (int frame = 0; frame < 75; ++frame) {
        view.time += 1.0 / 30.0;
        image = renderOnce(device, *renderer, scene, view, *target);
        struck += renderer->stats().waterStrikes;
        if (frame == 2) early = moved(3.0f, 5.0f);
        late = std::max(late, moved(3.0f, 5.0f));
        if (frame <= 11) {
            const float now = meanAround(image, at(0), at(0), 4).r - dark;
            leap = std::max(leap, now - foam);
            foam = now;
        }
        if (frame == 11) {
            const glm::vec3 white = meanAround(image, at(0), at(0), 4), before = meanAround(still, at(0), at(0), 4);
            std::printf("  the struck water %.0f %.0f %.0f, still %.0f %.0f %.0f\n", double(white.r), double(white.g),
                        double(white.b), double(before.r), double(before.g), double(before.b));
            CHECK(white.r > before.r + 40.0f, "foam where it struck");
            std::printf("  of %.0f levels at most %.0f from one picture to the next\n", double(foam), double(leap));
            CHECK(leap < 0.45f * foam, "it comes up over several pictures: %.0f of %.0f at once", double(leap),
                  double(foam));
        }
    }
    std::printf("  3 to 5 m from the middle the picture changes by %.1f at first, %.1f later\n", double(early),
                double(late));
    CHECK(struck == 1, "one blow goes into one step: %u", struck);
    CHECK(early < 2.0f && late > 3.0f, "the ring runs outwards: %.1f, then %.1f", double(early), double(late));
}

QUENCH_TEST(renderer_slow_hulls_leave_smooth_wakes) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.6f, -0.7f, 0.6f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    scene.setWater(desc);
    View view{.view = glm::lookAt(glm::vec3(0.0f, 30.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
              .fovY = 0.7f,
              .nearPlane = 0.1f,
              .time = 1.0};
    const auto white = [&](float speed) {
        const WakeId wake = scene.addWake({.halfLength = 3.3f, .halfWidth = 1.1f, .draft = 0.5f, .foam = 0.0f});
        view.time += 5.0; // starts the wake map anew
        std::vector<Rgba8> image;
        const std::vector<Rgba8> still = renderOnce(device, *renderer, scene, view, *target);
        constexpr int frames = 150;
        for (int frame = 0; frame <= frames; ++frame) {
            view.time += 1.0 / 30.0;
            const float x = 4.0f - speed * float(frames - frame) / 30.0f;
            scene.setWake(wake, {x, 0.0f, 0.0f}, {1.0f, 0.0f}, speed);
            image = renderOnce(device, *renderer, scene, view, *target);
        }
        scene.removeWake(wake);
        int count = 0;
        for (std::size_t i = 0; i < image.size(); ++i) count += int(image[i].r) > int(still[i].r) + 40;
        return count;
    };
    const int slow = white(1.8f), fast = white(5.0f);
    std::printf("  white pixels of %u: %d behind a hull at 1.8 m/s, %d at 5 m/s\n", kSize * kSize, slow, fast);
    CHECK(slow < 10, "a slow hull's waves do not break: %d pixels", slow);
    CHECK(fast > 200, "a fast one's do: %d pixels", fast);
}

// A small screw behind a slow boat leaves white water in the line of her way. With more air in it
// (WakePropellers::foam) it is a band without gaps for some lengths.
QUENCH_TEST(renderer_small_drives_leave_a_white_band) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.6f, -0.7f, 0.6f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    scene.setWater(desc);
    // 14.6 m of water across, +x to the right.
    View view{.view = glm::lookAt(glm::vec3(0.0f, 20.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
              .fovY = 0.7f,
              .nearPlane = 0.1f,
              .time = 1.0};
    const float perMetre = float(kSize) / 14.6f;
    constexpr float speed = 2.8f, screw = 6.5f;
    const int middle = int(kSize) / 2, from = middle + int((screw - 9.0f) * perMetre),
              to = middle + int((screw - 1.0f) * perMetre), beside = int(0.4f * perMetre);
    // The columns from 1 to 9 m behind the screw that have white water in the line of its way.
    const auto covered = [&](float foam) {
        const WakeId wake = scene.addWake({.halfLength = 3.3f, .halfWidth = 1.1f, .draft = 0.1f, .foam = 0.5f});
        view.time += 5.0; // starts the wake map anew
        const std::vector<Rgba8> still = renderOnce(device, *renderer, scene, view, *target);
        std::vector<Rgba8> image;
        constexpr int frames = 180;
        for (int frame = 0; frame <= frames; ++frame) {
            view.time += 1.0 / 30.0;
            const float x = screw - speed * float(frames - frame) / 30.0f;
            scene.setWakeWithLoads(
                wake, {x + 3.5f, 0.0f, 0.0f}, {1.0f, 0.0f}, speed, 1.0f, glm::vec2(0.0f),
                {.port = {x, 0.0f}, .direction = {-1.0f, 0.0f}, .thrust = {0.4f, 0.0f}, .radius = 0.23f, .foam = foam});
            image = renderOnce(device, *renderer, scene, view, *target);
        }
        scene.removeWake(wake);
        int columns = 0;
        for (int x = from; x < to; ++x) {
            bool white = false;
            for (int y = middle - beside; y <= middle + beside; ++y)
                white = white || int(at(image, x, y).r) > int(at(still, x, y).r) + 60;
            columns += white;
        }
        return columns;
    };
    const int thin = covered(1.0f), band = covered(4.0f), all = to - from;
    std::printf("  columns with white water: %d of %d, %d with four times the air\n", thin, all, band);
    CHECK(band >= all * 9 / 10, "the band has no gaps: %d of %d columns", band, all);
    CHECK(thin < all * 8 / 10, "less air leaves some: %d of %d columns", thin, all);
}

// A fast boat turns and cuts power. Compare the old arc of the screw with the tangent at the
// cut. Keep the unpowered hull in both runs to subtract the water it moves on its own.
QUENCH_TEST(renderer_propeller_track_keeps_its_bend) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.6f, -0.7f, 0.6f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    scene.setWater(desc);
    const glm::vec3 aim(-9.0f, 0.0f, 4.0f);
    View view{.view = glm::lookAt(aim + glm::vec3(0, 38, 0), aim, glm::vec3(0, 0, -1)),
              .fovY = 0.7f,
              .nearPlane = 0.1f,
              .time = 1.0};
    constexpr float speed = 14.0f, radius = 22.0f;
    const auto shaft = [](float angle) { return radius * glm::vec2(std::sin(angle), 1.0f - std::cos(angle)); };
    const auto run = [&](float thrust) {
        const auto wake = scene.addWake({.halfLength = 4.5f, .halfWidth = 1.5f, .draft = 0.0f, .planing = 1.0f});
        view.time += 5.0;
        std::vector<Rgba8> image;
        for (int step = -66; step <= 15; ++step) {
            view.time += 1.0 / 30.0;
            const float angle = speed * float(step) / (30.0f * radius);
            const glm::vec2 ahead(std::cos(angle), std::sin(angle));
            const glm::vec2 drive = shaft(angle), middle = drive + 4.5f * ahead;
            scene.setWakeWithLoads(wake, {middle.x, 0, middle.y}, ahead, speed, 0.0f, glm::vec2(0),
                                   {.port = drive,
                                    .direction = -ahead,
                                    .thrust = {step < 0 ? thrust : 0.0f, 0.0f},
                                    .radius = 0.38f,
                                    .lift = 0.0f});
            image = renderOnce(device, *renderer, scene, view, *target);
        }
        scene.removeWake(wake);
        return image;
    };
    const auto idle = run(0.0f), powered = run(0.55f);
    const float pixels = float(kSize) / (76.0f * std::tan(0.35f));
    const auto excess = [&](glm::vec2 at) {
        const auto p = glm::ivec2(0.5f * float(kSize) + pixels * (at - glm::vec2(aim.x, aim.z)));
        return meanAround(powered, p.x, p.y, 2).g - meanAround(idle, p.x, p.y, 2).g;
    };
    float arc = 0.0f, straight = 0.0f;
    for (int k = 0; k < 15; ++k) {
        const auto past = shaft(-0.49f - 0.04f * float(k));
        arc += excess(past) / 15.0f;
        straight += excess({past.x, 0.0f}) / 15.0f;
    }
    const float coast = excess(shaft(0.20f));
    std::printf("  half a second after cutting power: +%.1f on the arc, %+.1f on the tangent, %+.1f coasting\n",
                double(arc), double(straight), double(coast));
    CHECK(arc > 18.0f && arc > straight + 15.0f, "the submerged air stays on the bend");
    CHECK(std::abs(coast) < 6.0f, "no new jet after cutting power");
}

// Change a submerged plate from dark to red without advancing the water. Fresh pump wash must
// scatter light over it but leave some of the contrast visible through its gaps.
QUENCH_TEST(renderer_wash_lets_the_bed_show_through) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.6f, -0.7f, 0.6f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    scene.setWater(desc);
    const auto mesh = scene.addMesh(boxMesh({20.0f, 0.05f, 20.0f}).desc());
    REQUIRE(mesh, "%s", mesh.error().c_str());
    const InstanceId bed = scene.addInstance({.mesh = *mesh,
                                              .material = scene.addMaterial({.roughness = 1.0f}),
                                              .transform = glm::translate(glm::mat4(1), glm::vec3(0, -0.6f, 0))});
    View view{.view = glm::lookAt(glm::vec3(0.0f, 14.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
              .fovY = 0.7f,
              .nearPlane = 0.1f,
              .time = 1.0};
    const auto read = [&](float red) {
        scene.setInstanceColor(bed, {red, 0.02f, 0.02f, 1.0f});
        const auto image = renderOnce(device, *renderer, scene, view, *target);
        return meanAround(image, int(kSize / 2), int(kSize / 2), 3).r;
    };
    const float bare = read(0.01f), clear = read(1.0f) - bare;
    const WakeId id = scene.addWake({.halfLength = 3.0f, .halfWidth = 1.2f, .draft = 0.0f, .planing = 1.0f});
    for (int i = 0; i <= 30; ++i) {
        view.time += 1.0 / 30.0;
        const float x = 2.5f - 0.4f * float(30 - i);
        scene.setWakeWithLoads(
            id, {x + 3.0f, 0, 0}, {1, 0}, 12.0f, 0.0f, glm::vec2(0.0f),
            {.port = {x, 0}, .direction = {-1, 0}, .thrust = {1, 0}, .radius = 0.38f, .lift = 0.0f, .foam = 2.6f});
        renderOnce(device, *renderer, scene, view, *target);
    }
    const float pale = read(0.01f), through = read(1.0f) - pale;
    std::printf("  plate contrast %.1f in clear water and %.1f in wash, wash adds %.1f over dark\n", double(clear),
                double(through), double(pale - bare));
    CHECK(clear > 60.0f, "a visible red plate");
    CHECK(pale > bare + 30.0f, "the jet scatters light over the plate");
    CHECK(through > 0.10f * clear && through < 0.85f * clear, "the foam is translucent");
}

// From two metres under still water, looking straight up with a wide lens: the sky stands in Snell's window, a disc
// of 48.6 degrees around the zenith, and outside it the surface mirrors the dark water below. What lies in the water
// is seen through it: a red box six metres away has lost its red. From high above the lens is not in the water.
QUENCH_TEST(renderer_water_from_under_the_surface) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment e;
    e.sunGlow = e.sunDisc = glm::vec3(0.0f);
    scene.setEnvironment(e);
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(3.0f),
                    .direction = glm::normalize(glm::vec3(0.6f, -0.5f, -0.6f))});
    Result<MeshId> box = scene.addMesh(boxMesh(glm::vec3(1.0f)).desc());
    REQUIRE(box, "%s", box.error().c_str());
    const MaterialId red = scene.addMaterial({.baseColor = glm::vec4(0.9f, 0.05f, 0.05f, 1.0f), .roughness = 0.9f});
    scene.addInstance(
        {.mesh = *box, .material = red, .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -2.0f, -7.0f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const glm::vec3 eye(0.0f, -2.0f, 0.0f);
    const int middle = int(kSize) / 2;

    // Straight up, 126 degrees from edge to edge: the window's rim is 57.6% of the way from the middle to an edge.
    const View up{.view = glm::lookAt(eye, eye + glm::vec3(0, 1, 0), glm::vec3(0, 0, -1)),
                  .fovY = 2.2f,
                  .nearPlane = 0.1f,
                  .time = 2.0};
    const std::vector<Rgba8> window = renderOnce(device, *renderer, scene, up, *target);
    CHECK(renderer->stats().waterUnder, "the lens is in the water");
    const glm::vec3 zenith = meanAround(window, middle, middle, 4), inside = meanAround(window, middle + 18, middle, 3),
                    outside = meanAround(window, middle + 40, middle, 3);
    std::printf("  looking up from 2 m: the zenith %.0f %.0f %.0f, 30 degrees off %.0f %.0f %.0f, outside the window "
                "%.0f %.0f %.0f\n",
                double(zenith.r), double(zenith.g), double(zenith.b), double(inside.r), double(inside.g),
                double(inside.b), double(outside.r), double(outside.g), double(outside.b));
    CHECK(zenith.b > 90.0f && zenith.b > zenith.r, "the sky stands over the viewer: %.0f %.0f %.0f", double(zenith.r),
          double(zenith.g), double(zenith.b));
    CHECK(inside.b > 0.6f * zenith.b, "and around the zenith: %.0f against %.0f", double(inside.b), double(zenith.b));
    CHECK(outside.b < 0.6f * zenith.b && outside.g < 0.6f * zenith.g,
          "outside the window the surface mirrors the deep: %.0f %.0f %.0f", double(outside.r), double(outside.g),
          double(outside.b));

    // Level, at the box 6 m away in the water.
    const View level{.view = glm::lookAt(eye, glm::vec3(0.0f, -2.0f, -7.0f), glm::vec3(0, 1, 0)),
                     .fovY = 0.9f,
                     .nearPlane = 0.1f,
                     .time = 2.0};
    const std::vector<Rgba8> wet = renderOnce(device, *renderer, scene, level, *target);
    CHECK(renderer->stats().waterUnder, "the lens is in the water");
    const glm::vec3 inWater = meanAround(wet, middle, middle, 3);
    renderer->setSettings(plainSettings(Water::Off));
    const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, level, *target);
    CHECK(!renderer->stats().waterUnder, "no water, no view from under it");
    const glm::vec3 inAir = meanAround(dry, middle, middle, 3);
    std::printf("  a red box 6 m away: %.0f %.0f %.0f in air, %.0f %.0f %.0f through the water\n", double(inAir.r),
                double(inAir.g), double(inAir.b), double(inWater.r), double(inWater.g), double(inWater.b));
    CHECK(inAir.r > 80.0f && inAir.r > 3.0f * inAir.b, "the box is red in air: %.0f %.0f %.0f", double(inAir.r),
          double(inAir.g), double(inAir.b));
    CHECK(inWater.r < 0.5f * inAir.r && inWater.b > inWater.r, "the water takes its red: %.0f %.0f %.0f",
          double(inWater.r), double(inWater.g), double(inWater.b));

    // The whole picture is in the water: no pixel is left as it was in air.
    CHECK(changedPixels(wet, dry) > int(kSize * kSize) * 95 / 100, "%d of %d pixels fogged", changedPixels(wet, dry),
          int(kSize * kSize));

    renderer->setSettings(plainSettings(Water::Low));
    const View high{.view = glm::lookAt(glm::vec3(0.0f, 30.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
                    .fovY = 0.7f,
                    .nearPlane = 0.1f,
                    .time = 2.0};
    renderOnce(device, *renderer, scene, high, *target);
    CHECK(renderer->stats().water == Water::Low && !renderer->stats().waterUnder, "from 30 m above the lens is dry");
}

// A water with an end: a pond of 8 m by 8 m over a pale ground a metre under its level. Inside the rectangle the
// ground is seen through water, outside it the picture is the dry one, and a camera under the level outside the
// rectangle is not in the water.
QUENCH_TEST(renderer_water_ends_at_its_bounds) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Low));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.05f, -1.0f, 0.05f))});
    Result<MeshId> plane = scene.addMesh(planeMesh(glm::vec2(40.0f)).desc());
    REQUIRE(plane, "%s", plane.error().c_str());
    const MaterialId pale = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .roughness = 1.0f});
    scene.addInstance(
        {.mesh = *plane, .material = pale, .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.0f, 0.0f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    desc.centre = glm::vec2(2.0f, 0.0f);
    desc.halfExtent = glm::vec2(4.0f, 4.0f);
    CHECK(desc.bounded() && desc.contains({5.9f, 3.9f}) && !desc.contains({-2.1f, 0.0f}) &&
              !desc.contains({2.0f, 4.1f}),
          "the pond's rectangle");
    CHECK(!water::WaterDesc{}.bounded() && water::WaterDesc{}.contains({1e6f, -1e6f}), "a sea has no end");
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // From 14 m straight above the origin: 16 m of ground across (15 m to the ground), 6 pixels a metre.
    const View view{.view = glm::lookAt(glm::vec3(0.0f, 14.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0, 0, -1)),
                    .fovY = 0.98f,
                    .nearPlane = 0.1f,
                    .time = 1.0};
    const std::vector<Rgba8> wet = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().water == Water::Low && !renderer->stats().waterUnder, "the pond is drawn");
    renderer->setSettings(plainSettings(Water::Off));
    const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, view, *target);

    // The picture's metres per pixel on the water's level (14 m away).
    const float perPixel = 2.0f * 14.0f * std::tan(0.49f) / float(kSize);
    int inside = 0, wetInside = 0, outside = 0, wetOutside = 0;
    for (int y = 0; y < int(kSize); ++y)
        for (int x = 0; x < int(kSize); ++x) {
            const glm::vec2 xz((float(x) + 0.5f - 0.5f * float(kSize)) * perPixel,
                               (float(y) + 0.5f - 0.5f * float(kSize)) * perPixel);
            const glm::vec2 from = glm::abs(xz - desc.centre);
            const Rgba8 a = at(dry, x, y), b = at(wet, x, y);
            const bool changed = std::abs(a.r - b.r) > 2 || std::abs(a.g - b.g) > 2 || std::abs(a.b - b.b) > 2;
            if (from.x < 3.5f && from.y < 3.5f) {
                ++inside;
                if (changed) ++wetInside;
            } else if (from.x > 4.5f || from.y > 4.5f) {
                ++outside;
                if (changed) ++wetOutside;
            }
        }
    std::printf("  the pond: %d of %d pixels inside it are water, %d of %d outside it\n", wetInside, inside, wetOutside,
                outside);
    CHECK(inside > 1000 && wetInside == inside, "water all over the pond: %d of %d pixels", wetInside, inside);
    CHECK(outside > 2000 && wetOutside == 0, "none outside it: %d of %d pixels", wetOutside, outside);

    // Under the pond's level beside it (a cellar): not in the water. In the pond: in it.
    renderer->setSettings(plainSettings(Water::Low));
    const auto under = [&](glm::vec3 eye) {
        const View v{.view = glm::lookAt(eye, eye + glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0, 1, 0)),
                     .fovY = 0.9f,
                     .nearPlane = 0.1f,
                     .time = 1.0};
        renderOnce(device, *renderer, scene, v, *target);
        return renderer->stats().waterUnder;
    };
    CHECK(under(glm::vec3(2.0f, -0.5f, 0.0f)), "a camera in the pond is in the water");
    CHECK(!under(glm::vec3(-6.0f, -0.5f, 0.0f)), "a camera beside the pond is not");
}

// The floor of a water with an end by rays (WaterRefraction::RayTraced): a pool behind a deck, seen from 6 m away
// and 1.6 m up. The bent line of sight of the water by the near wall lands on a dark strip of the floor that the
// deck hides from the camera (the straight line to it passes through the deck), so the frame's image has nothing of
// it: the rays show it, the screen-space way shows the pale floor farther out instead.
QUENCH_TEST(renderer_water_traces_its_floor) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings(Water::Medium);
    settings.waterReflections = false;
    settings.waterCaustics = false;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.4f),
                    .direction = glm::normalize(glm::vec3(0.05f, -1.0f, 0.05f))});
    Result<MeshId> plane = scene.addMesh(planeMesh(glm::vec2(40.0f)).desc());
    Result<MeshId> strip = scene.addMesh(boxMesh(glm::vec3(1.5f, 0.02f, 4.0f)).desc());
    Result<MeshId> deck = scene.addMesh(boxMesh(glm::vec3(10.0f, 0.8f, 10.0f)).desc());
    REQUIRE(plane && strip && deck, "the meshes");
    const MaterialId pale = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .roughness = 1.0f});
    const MaterialId dark = scene.addMaterial({.baseColor = glm::vec4(0.02f, 0.02f, 0.02f, 1.0f), .roughness = 1.0f});
    const auto place = [](glm::vec3 at) { return glm::translate(glm::mat4(1.0f), at); };
    // The floor 1.5 m under the level, the strip on it from the near wall to 3 m out, the deck up to the wall.
    scene.addInstance({.mesh = *plane, .material = pale, .transform = place({0.0f, -1.5f, 0.0f})});
    scene.addInstance({.mesh = *strip, .material = dark, .transform = place({1.5f, -1.48f, 0.0f})});
    scene.addInstance({.mesh = *deck, .material = pale, .transform = place({-10.0f, -0.75f, 0.0f})});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    desc.centre = glm::vec2(6.0f, 0.0f);
    desc.halfExtent = glm::vec2(6.0f, 4.0f);
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const glm::vec3 eye(-6.0f, 1.6f, 0.0f);
    const float fovY = 0.4f;
    const View view{.view = glm::lookAt(eye, glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(0, 1, 0)),
                    .fovY = fovY,
                    .nearPlane = 0.1f,
                    .time = 1.0};
    // The picture's row of the water x metres out from the near wall.
    const auto rowOf = [&](float x) {
        const float below = std::atan(eye.y / (x - eye.x)) - std::atan(eye.y / (4.0f - eye.x));
        return int(0.5f * float(kSize) * (1.0f + std::tan(below) / std::tan(0.5f * fovY)));
    };
    const int nearRow = rowOf(0.7f), farRow = rowOf(9.0f);
    const auto settled = [&] {
        std::vector<Rgba8> pixels;
        for (int f = 0; f < 3; ++f) pixels = renderOnce(device, *renderer, scene, view, *target);
        return pixels;
    };

    const std::vector<Rgba8> screen = settled();
    CHECK(renderer->stats().water == Water::Medium && !renderer->stats().waterFloorTraced, "the frame's image");
    settings.waterRefraction = WaterRefraction::RayTraced;
    renderer->setSettings(settings);
    const std::vector<Rgba8> traced = settled();
    const glm::vec3 nearScreen = meanAround(screen, int(kSize) / 2, nearRow, 2);
    const glm::vec3 nearTraced = meanAround(traced, int(kSize) / 2, nearRow, 2);
    const glm::vec3 farScreen = meanAround(screen, int(kSize) / 2, farRow, 2);
    const glm::vec3 farTraced = meanAround(traced, int(kSize) / 2, farRow, 2);
    std::printf("  by the near wall (row %d): the image %.0f %.0f %.0f, rays %.0f %.0f %.0f; farther out (row %d): "
                "%.0f %.0f %.0f, %.0f %.0f %.0f\n",
                nearRow, nearScreen.r, nearScreen.g, nearScreen.b, nearTraced.r, nearTraced.g, nearTraced.b, farRow,
                farScreen.r, farScreen.g, farScreen.b, farTraced.r, farTraced.g, farTraced.b);
    const bool named = std::ranges::any_of(renderer->fallbacks(), [](const std::string& line) {
        return line.starts_with("ray-traced water floor: ") && line.ends_with("; the frame's image");
    });
    if (renderer->effects().waterRefraction != WaterRefraction::RayTraced) {
        CHECK(!device.caps().rayTracing, "ray tracing on the device, the frame's image in the renderer");
        CHECK(named, "Renderer::fallbacks names the fallback");
        CHECK(!renderer->stats().waterFloorTraced, "no rays");
        CHECK(glm::distance(nearScreen, nearTraced) < 2.0f && glm::distance(farScreen, farTraced) < 2.0f,
              "the fallback is the same picture");
        return;
    }
    CHECK(!named && renderer->stats().waterFloorTraced, "the floor is traced");
    CHECK(nearTraced.g < nearScreen.g - 40.0f, "the hidden dark strip shows by the wall: %.0f against %.0f",
          nearTraced.g, nearScreen.g);
    CHECK(glm::distance(farScreen, farTraced) < 16.0f, "the floor the image shows looks the same either way");

    // A sea has no floor to trace, and from under the water nothing is.
    renderer->setSettings(plainSettings(Water::Low));
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(!renderer->stats().waterFloorTraced, "Low does not bend the view");
    renderer->setSettings(settings);
    scene.setWater(water::WaterDesc{});
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(!renderer->stats().waterFloorTraced, "a sea has no rectangle to trace");
}

// A caster two metres above the sea and two metres to the left of the centre casts onto
// the centre. There is no bed or other opaque receiver at that pixel for the prepass to find.
QUENCH_TEST(renderer_water_traces_the_sun) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings(Water::Medium);
    settings.shadowCascades = 2;
    settings.shadowDistance = 32.f;
    settings.shadowSoftness = 0.f;
    settings.sunShadows = SunShadows::RayTraced;
    settings.waterReflections = false;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(4.f),
                    .direction = glm::normalize(glm::vec3(1.f, -1.f, 0.f))});
    auto box = scene.addMesh(boxMesh({0.7f, 0.1f, 0.7f}).desc());
    REQUIRE(box, "%s", box.error().c_str());
    const auto atHeight = [](float y) { return glm::translate(glm::mat4(1.f), glm::vec3(-2.f, y, 0.f)); };
    const auto caster = scene.addInstance({.mesh = *box, .material = scene.addMaterial({}), .transform = atHeight(2)});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.f;
    desc.look.scattering = glm::vec3(0.04f); // strong direct light signal even without a bed
    scene.setWater(desc);
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0, 9, 0), glm::vec3(0), glm::vec3(0, 0, -1)), .fovY = 0.7f};
    const auto sample = [&] {
        auto pixels = renderOnce(device, *renderer, scene, view, *target);
        return meanAround(pixels, 48, 48).g;
    };
    const float shadow = sample();
    const bool traced = renderer->effects().sunShadows == SunShadows::RayTraced;
    CHECK(traced == device.caps().rayTracing, "the native ray path must run when available");
    CHECK(renderer->stats().waterSunTraced == traced, "water follows active sun mode");
    scene.setTransform(caster, atHeight(4));
    const float lit = sample();
    std::printf("  water green in shadow %.1f, out of shadow %.1f, traced %d\n", shadow, lit, int(traced));
    CHECK(lit > shadow + 30.f, "the shadow moved off the water sample: %.1f -> %.1f", shadow, lit);
    scene.setTransform(caster, atHeight(2));
    desc.halfExtent = glm::vec2(2.5f);
    scene.setWater(desc);
    const float basin = sample();
    CHECK(renderer->stats().waterSunTraced == traced && basin < lit - 30.f, "bounded water shadow: %.1f", basin);
    settings.sunShadows = SunShadows::ShadowMaps;
    renderer->setSettings(settings);
    const float maps = sample();
    CHECK(!renderer->stats().waterSunTraced && maps < lit - 30.f, "back to cascades: %.1f", maps);
    settings.shadowCascades = 0;
    renderer->setSettings(settings);
    CHECK(sample() > shadow + 30.f, "no stale mask with shadows disabled");
}

// The eye can see the sea under a low deck. With no sun, a black background and reflections off,
// only the light scattered in the water can change as the deck covers first one patch, then the other.
QUENCH_TEST(renderer_water_traces_sky_under_cover) {
    QUENCH_GPU_DEVICE(device);
    if (!device.caps().rayTracing) QUENCH_SKIP("requires ray tracing");
    auto settings = plainSettings(Water::Medium);
    settings.shadowCascades = 2;
    settings.sunShadows = SunShadows::RayTraced;
    settings.shadowRays = 4;
    settings.waterReflections = false;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment sky = sunOnly();
    sky.skyAmbient = glm::vec3(1.f);
    scene.setEnvironment(sky);
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.f;
    desc.look.scattering = glm::vec3(0.04f);
    scene.setWater(desc);
    auto slab = scene.addMesh(boxMesh({1.45f, 0.05f, 1.5f}).desc());
    REQUIRE(slab, "%s", slab.error().c_str());
    const auto deckAt = [](float x) { return glm::translate(glm::mat4(1.f), glm::vec3(x, 0.8f, 0.f)); };
    const auto deck = scene.addInstance({.mesh = *slab, .material = scene.addMaterial({}), .transform = deckAt(-1.8f)});
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view{.view = glm::lookAt(glm::vec3(0, 1.3f, 6), glm::vec3(0), glm::vec3(0, 1, 0)), .fovY = 0.94f};
    const auto left = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->effects().sunShadows == SunShadows::RayTraced, "native ray shadows");
    scene.setTransform(deck, deckAt(1.8f));
    const auto right = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(left.size() == kSize * kSize && right.size() == left.size(), "water captures");
    // At the waterline x = -1.8 and +1.8 m project to columns 20 and 75.
    const float coveredLeft = meanAround(left, 20, 48, 2).g, openLeft = meanAround(right, 20, 48, 2).g;
    const float coveredRight = meanAround(right, 75, 48, 2).g, openRight = meanAround(left, 75, 48, 2).g;
    CHECK(openLeft > coveredLeft + 12.f, "light returns on the left: %.1f -> %.1f", coveredLeft, openLeft);
    CHECK(openRight > coveredRight + 12.f, "the right falls into shade: %.1f -> %.1f", openRight, coveredRight);

    // Both path modes have their own treatment of light scattered in the water. The
    // sky is black in the mirror, so only the visibility of the ambient term can explain the change.
    settings.pathTracer = true;
    for (const bool live : {false, true}) {
        if (live && !device.caps().denoisedUpscaling) continue;
        settings.upscaling = live ? Upscaling::TemporalDenoised : Upscaling::Bilinear;
        renderer->setSettings(settings);
        if (!renderer->effects().pathTracer) break;
        REQUIRE(renderer->effects().pathLive == live, "requested path mode");
        const auto waterAt = [&](float x) {
            scene.setTransform(deck, deckAt(x));
            std::vector<Rgba8> frame;
            for (int i = 0; i < 32; ++i) frame = renderOnce(device, *renderer, scene, view, *target);
            return meanAround(frame, 20, 48, 2).g;
        };
        const float shaded = waterAt(-1.8f), open = waterAt(1.8f);
        std::printf("  %s water under cover %.1f, open %.1f\n", live ? "live" : "mean", shaded, open);
        CHECK(open > shaded + 12.f, "deck shades water with paths: %.1f -> %.1f", shaded, open);
    }
}

// The path tracer meets the water too: still water over a pale bed and over the deep has the colours of the real-time
// frame, a red box over it is mirrored in it, the inside of a dry hull has none, and the mean stands while the time
// does.
QUENCH_TEST(renderer_path_tracer_water) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings(Water::Medium);
    settings.pathTracer = true;
    settings.pathBounces = 4;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!renderer->effects().pathTracer) QUENCH_SKIP("no ray tracing: no path tracer");
    CHECK(renderer->effects().water == Water::Medium, "the path tracer keeps the water");
    Scene scene(device);
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(3.0f),
                    .direction = glm::normalize(glm::vec3(0.4f, -0.8f, 0.2f))});
    auto plane = scene.addMesh(planeMesh(glm::vec2(8.0f)).desc());
    auto box = scene.addMesh(boxMesh(glm::vec3(1.0f)).desc());
    REQUIRE(plane && box, "meshes");
    // The bed under the left half of the view.
    scene.addInstance(
        {.mesh = *plane,
         .material = scene.addMaterial({.baseColor = glm::vec4(0.7f, 0.65f, 0.5f, 1.0f), .roughness = 1.0f}),
         .transform = glm::translate(glm::mat4(1.0f), glm::vec3(-8.0f, -1.5f, 0.0f)),
         .waterBed = true});
    water::WaterDesc desc;
    desc.sea.windSpeed = 0.0f;
    desc.sea.swellHeight = 0.0f;
    desc.look.foam = 0.0f;
    scene.setWater(desc);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View down{.view = glm::lookAt(glm::vec3(0, 14, 0), glm::vec3(0), glm::vec3(0, 0, -1)),
                    .fovY = 0.7f,
                    .nearPlane = 0.1f,
                    .time = 5.0};
    const auto traced = [&](const View& view, int samples) {
        std::vector<Rgba8> pixels;
        for (int i = 0; i < samples; ++i) pixels = renderOnce(device, *renderer, scene, view, *target);
        return pixels;
    };
    const std::vector<Rgba8> paths = traced(down, 192);
    CHECK(renderer->stats().pathSamples == 192 && renderer->stats().water == Water::Medium,
          "%u samples in the mean on still time", renderer->stats().pathSamples);
    settings.pathTracer = false;
    renderer->setSettings(settings);
    const std::vector<Rgba8> raster = traced(down, 2);
    const glm::vec3 shoal = meanAround(paths, 20, 48), deep = meanAround(paths, 76, 48);
    const glm::vec3 shoalRaster = meanAround(raster, 20, 48), deepRaster = meanAround(raster, 76, 48);
    std::printf("  over the bed: paths %.0f %.0f %.0f, raster %.0f %.0f %.0f; the deep: paths %.0f %.0f %.0f, raster "
                "%.0f %.0f %.0f\n",
                double(shoal.r), double(shoal.g), double(shoal.b), double(shoalRaster.r), double(shoalRaster.g),
                double(shoalRaster.b), double(deep.r), double(deep.g), double(deep.b), double(deepRaster.r),
                double(deepRaster.g), double(deepRaster.b));
    CHECK(glm::distance(shoal, shoalRaster) < 36.0f, "the shallows look as in the real-time frame");
    CHECK(glm::distance(deep, deepRaster) < 24.0f, "the deep looks as in the real-time frame");
    CHECK(glm::distance(shoal, deep) > 30.0f, "the bed shows through the water");

    // For play: one path a frame, the first surface from the prepass, finished by the denoising upscaler. The same
    // picture, and a sheet that no ray meets is in it.
    if (device.caps().denoisedUpscaling) {
        settings.pathTracer = true;
        settings.upscaling = Upscaling::TemporalDenoised;
        renderer->setSettings(settings);
        CHECK(renderer->effects().pathLive && renderer->effects().upscaling == Upscaling::TemporalDenoised, "live");
        const std::vector<Rgba8> live = traced(down, 48);
        const glm::vec3 a = meanAround(live, 20, 48), b = meanAround(live, 76, 48);
        std::printf("  live: over the bed %.0f %.0f %.0f, the deep %.0f %.0f %.0f\n", double(a.r), double(a.g),
                    double(a.b), double(b.r), double(b.g), double(b.b));
        CHECK(glm::distance(a, shoal) < 24.0f && glm::distance(b, deep) < 24.0f, "live as the mean");
        const InstanceId sheet = scene.addInstance(
            {.mesh = *box,
             .material = scene.addMaterial({.baseColor = glm::vec4(0.9f, 0.05f, 0.05f, 1.0f), .roughness = 1.0f}),
             .transform = glm::translate(glm::mat4(1.0f), glm::vec3(3.4f, 1.0f, 0.0f)),
             .rayTraced = false});
        const glm::vec3 red = meanAround(traced(down, 32), 76, 48, 2);
        CHECK(red.r > 60.0f && red.r > 2.0f * red.b, "what no ray meets is lit and drawn: %.0f %.0f %.0f",
              double(red.r), double(red.g), double(red.b));
        scene.removeInstance(sheet);
        settings.upscaling = Upscaling::Bilinear;
    }

    // A box over the deep, mirrored; then a dry hull where its image was.
    settings.pathTracer = true;
    renderer->setSettings(settings);
    scene.addInstance({.mesh = *box,
                       .material = scene.addMaterial({.emissive = glm::vec3(20.0f, 0.0f, 0.0f)}),
                       .transform = glm::translate(glm::mat4(1.0f), glm::vec3(8.0f, 1.5f, -6.0f))});
    const View across{.view = glm::lookAt(glm::vec3(8, 1.5f, 6), glm::vec3(8, 0, -2), glm::vec3(0, 1, 0)),
                      .fovY = 0.9f,
                      .nearPlane = 0.1f,
                      .time = 5.0};
    // The mirrored box's middle: the ray to its image at y = -1.5.
    const glm::vec4 clip = glm::perspective(across.fovY, 1.0f, 0.1f, 100.0f) * across.view * glm::vec4(8, -1.5f, -6, 1);
    const int row = int((0.5f - 0.5f * clip.y / clip.w) * float(kSize));
    const glm::vec3 image = meanAround(traced(across, 64), 48, row, 2);
    CHECK(image.r > 1.5f * image.b, "the box in the water: %.0f %.0f %.0f", double(image.r), double(image.g),
          double(image.b));
    if (device.caps().denoisedUpscaling) {
        settings.upscaling = Upscaling::TemporalDenoised;
        renderer->setSettings(settings);
        REQUIRE(renderer->effects().pathLive, "live mirror");
        const auto live = traced(across, 32);
        const auto reflected = meanAround(live, 48, row, 2), beside = meanAround(live, 29, row, 2);
        CHECK(reflected.r > 1.5f * reflected.b && reflected.r > beside.r + 40.f,
              "live preserves the red reflection and its edge: %.0f inside, %.0f outside", reflected.r, beside.r);
        settings.upscaling = Upscaling::Bilinear;
        renderer->setSettings(settings);
    }
    desc.dryHull = {.transform = glm::translate(glm::mat4(1.0f), glm::vec3(8, 0, 0)),
                    .halfLength = 3.0f,
                    .halfHeight = 1.0f,
                    .halfWidths = {2, 2, 2, 2, 2}};
    scene.setWater(desc);
    const glm::vec3 dry = meanAround(traced(across, 64), 48, row, 2);
    CHECK(dry.r < 1.2f * dry.b + 4.0f, "no water in the hull: %.0f %.0f %.0f", double(dry.r), double(dry.g),
          double(dry.b));

    // The waves move with the time: the mean starts again.
    View later = across;
    later.time = 5.1;
    traced(later, 1);
    CHECK(renderer->stats().pathSamples == 1, "restarted: %u samples", renderer->stats().pathSamples);

    // Keep both the clock and the random sequence fixed over the distant, unbounded sea.
    // The wind field alone must change the picture, and changing it must restart the mean.
    desc.dryHull = {};
    desc.sea.windSpeed = 7.0f;
    desc.sea.swellHeight = 0.4f;
    desc.look.windPatches = 0.0f;
    scene.setWater(desc);
    const View far{.view = glm::lookAt(glm::vec3(0, 15, 450), glm::vec3(0), glm::vec3(0, 1, 0)),
                   .fovY = 0.24f,
                   .nearPlane = 0.1f,
                   .time = 3.0};
    const auto even = traced(far, 8);
    desc.look.windPatches = 1.0f;
    scene.setWater(desc);
    const auto gusts = traced(far, 8);
    REQUIRE(even.size() == kSize * kSize && gusts.size() == even.size(), "distant water captures");
    CHECK(renderer->stats().pathSamples == 8, "new wind field restarts the mean");
    const int changed = changedPixels(even, gusts, 3);
    CHECK(changed > int(even.size()) / 40, "wind patches on the distant sea changed %d pixels", changed);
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
    // The floor by rays: with the ray lighting shaders, and where the view is bent at all.
    s.water = Water::Medium;
    s.waterRefraction = WaterRefraction::RayTraced;
    CHECK(selectEffects(s, support).waterRefraction == WaterRefraction::Screen, "no rays: the frame's image");
    support.rayTracing = true;
    support.rayLighting = true;
    CHECK(selectEffects(s, support).waterRefraction == WaterRefraction::RayTraced, "traced where the device can");
    s.water = Water::Low;
    CHECK(selectEffects(s, support).waterRefraction == WaterRefraction::Screen, "Low does not bend the view");
}
