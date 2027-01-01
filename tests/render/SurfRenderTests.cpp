// The surf of the scene's water at rock and walls (docs/water.md, "Surf on rocks and walls"): small offscreen renders
// checked by their pixels. What switches it on and off, the foam at a wall and the lee that leaves none, the stone it
// wets, and the water that a blow throws into the air.

#include "GpuTest.h"

#include <quench/render/MeshBuilder.h>
#include <quench/render/Projection.h>
#include <quench/render/Renderer.h>
#include <quench/water/Shelter.h>
#include <quench/water/Surf.h>
#include <quench/water/Water.h>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

using namespace quench;
using namespace quench::render;
using test::Rgba8;

namespace {

constexpr std::uint32_t kSize = 96;
constexpr int kPixels = int(kSize * kSize);

Result<gpu::Texture> makeTarget(gpu::Device& device) {
    return device.createTexture({.format = gpu::TextureFormat::Rgba8Unorm,
                                 .usage = gpu::TextureUsage::ColorTarget,
                                 .width = kSize,
                                 .height = kSize,
                                 .name = "surf test target"});
}

// Nothing that varies between frames or blurs across pixels.
RenderSettings plainSettings(Water water, bool surf = true) {
    RenderSettings s;
    s.antiAliasing = AntiAliasing::None;
    s.bloom = false;
    s.shadowCascades = 0;
    s.vignette = 0.0f;
    s.dither = false;
    s.water = water;
    s.waterSurf = surf;
    return s;
}

std::vector<Rgba8> renderOnce(gpu::Device& device, Renderer& renderer, Scene& scene, const View& view,
                              const gpu::Texture& target) {
    gpu::CommandBuffer commands = device.acquireCommandBuffer();
    renderer.render(scene, view, commands, target);
    CHECK(commands.submit(), "submit");
    return test::readRgba8(device, target);
}

int light(Rgba8 c) { return (int(c.r) * 2 + int(c.g) * 5 + int(c.b)) / 8; }
Rgba8 at(const std::vector<Rgba8>& pixels, int x, int y) { return pixels[std::size_t(y) * kSize + std::size_t(x)]; }

int changed(const std::vector<Rgba8>& a, const std::vector<Rgba8>& b, int tolerance, int fromRow = 0,
            int toRow = int(kSize)) {
    int count = 0;
    for (int y = fromRow; y < toRow; ++y)
        for (int x = 0; x < int(kSize); ++x) count += test::near(at(a, x, y), at(b, x, y), tolerance) ? 0 : 1;
    return count;
}

Environment dimSky() {
    Environment e;
    e.skyZenith = e.skyHorizon = e.skyGround = glm::vec3(0.12f, 0.14f, 0.18f);
    e.skyAmbient = e.groundAmbient = glm::vec3(0.12f, 0.14f, 0.18f);
    e.sunGlow = e.sunDisc = glm::vec3(0.0f);
    e.atmosphere = 0.0f;
    return e;
}

// Seven metres of water, and in it a wall along x whose face at z = 0 looks at the waves. It stands `top` metres high.
struct Coast {
    static constexpr float kDeep = 7.0f, kThick = 8.0f, kHalf = 40.0f;
    float top = 2.0f;
    float depthAt(glm::vec2 p) const { return p.y > 0.0f && p.y < kThick && std::abs(p.x) < kHalf ? -top : kDeep; }
    // The wall and the bed, which the water knows as its shore.
    bool build(Scene& scene, float windSpeed) const {
        scene.setEnvironment(dimSky());
        scene.addLight({.type = LightType::Directional,
                        .color = glm::vec3(2.6f),
                        .direction = glm::normalize(glm::vec3(0.25f, -1.0f, 0.35f))});
        const MaterialId stone = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.48f, 0.45f, 1.0f), .roughness = 1});
        Result<MeshId> plane = scene.addMesh(planeMesh(glm::vec2(200.0f)).desc());
        Result<MeshId> box = scene.addMesh(boxMesh({kHalf, 0.5f * (kDeep + top), 0.5f * kThick}).desc());
        if (!plane || !box) return false;
        scene.addInstance({.mesh = *plane,
                           .material = stone,
                           .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -kDeep, 0.0f)),
                           .waterBed = true});
        scene.addInstance(
            {.mesh = *box,
             .material = stone,
             .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.5f * (top - kDeep), 0.5f * kThick)),
             .waterBed = true});
        scene.setWater(sea(windSpeed));
        return true;
    }
    static water::WaterDesc sea(float windSpeed) {
        water::WaterDesc desc;
        desc.sea.windSpeed = windSpeed;
        desc.sea.windDirection = {0.0f, 1.0f}; // onto the wall
        return desc;
    }
    water::Surf surf() const {
        water::SurfDesc desc;
        desc.depth = [coast = *this](glm::vec2 p) { return coast.depthAt(p); };
        desc.reach = 80.0f;
        return water::Surf(std::move(desc));
    }
};

// Looks straight down on the face from 40 m: 39 m across, the sea at the top of the picture, the wall at the bottom.
View fromAbove(double time) {
    return {.view = glm::lookAt(glm::vec3(0.0f, 40.0f, -12.0f), glm::vec3(0.0f, 0.0f, -12.0f), glm::vec3(0, 0, -1)),
            .fovY = 0.9f,
            .nearPlane = 0.1f,
            .time = time};
}

// The sea at the wall for some seconds: the last picture, and what the finder told meanwhile.
struct Run {
    std::vector<Rgba8> picture;
    RenderStats stats;
    int blows = 0;
    std::vector<water::SurfPlace> places;
};
Run runSea(gpu::Device& device, Renderer& renderer, Scene& scene, const Coast& coast, float windSpeed,
           const water::ShelterField& lee, View view, double seconds, const gpu::Texture& target) {
    const water::Waves waves(Coast::sea(windSpeed).sea, {.cascades = 4, .resolution = 64});
    water::Surface surface;
    water::Surf surf = coast.surf();
    scene.clearWaterSurf();
    scene.setWaterShelter(lee);
    const double end = view.time;
    Run run;
    constexpr double kStep = 1.0 / 30.0;
    for (int i = int(seconds / kStep); i >= 0; --i) {
        view.time = end - double(i) * kStep;
        surface.evaluate(waves, view.time);
        surface.setShelter(lee);
        surf.update(waves, surface, glm::vec3(0.0f, 5.0f, -12.0f));
        run.blows += int(surf.blows().size());
        scene.setWaterSurf(surf);
        run.picture = renderOnce(device, renderer, scene, view, target);
    }
    run.stats = renderer.stats();
    run.places.assign(surf.places().begin(), surf.places().end());
    return run;
}

// The same share of the waves everywhere, as a field of one square 400 m wide.
water::ShelterField allOver(float share) {
    auto maps = std::make_shared<water::ShelterMaps>();
    maps->resolution = 64;
    maps->count = 1;
    maps->places[0] = glm::vec4(0.0f, 0.0f, 1.0f / 400.0f, 0.0f);
    maps->texels.assign(std::size_t(64 * 64 * 4), std::uint8_t(std::lround(share / QUENCH_WATER_SHELTER_TOP * 255.0f)));
    return {.maps = std::move(maps)};
}

} // namespace

// Without a steep shore in reach, and with the setting off, the sea is drawn as it was, to the bit.
QUENCH_TEST(renderer_water_surf_only_at_steep_shores) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = fromAbove(31.0);
    const water::Waves waves(Coast::sea(8.0f).sea, {.cascades = 4, .resolution = 64});
    water::Surface surface;
    surface.evaluate(waves, view.time);
    {
        // A beach of one in twenty.
        Scene scene(device);
        scene.setEnvironment(dimSky());
        scene.addLight({.type = LightType::Directional,
                        .color = glm::vec3(2.6f),
                        .direction = glm::normalize(glm::vec3(0.25f, -1.0f, 0.35f))});
        Result<MeshId> plane = scene.addMesh(planeMesh(glm::vec2(200.0f)).desc());
        REQUIRE(plane, "%s", plane.error().c_str());
        scene.addInstance(
            {.mesh = *plane,
             .material = scene.addMaterial({.baseColor = glm::vec4(0.6f, 0.55f, 0.4f, 1), .roughness = 1}),
             .transform = glm::rotate(glm::mat4(1.0f), -std::atan(0.05f), glm::vec3(1, 0, 0)),
             .waterBed = true});
        scene.setWater(Coast::sea(8.0f));
        const std::vector<Rgba8> before = renderOnce(device, *renderer, scene, view, *target);
        const float memory = renderer->stats().waterBedLayers;
        water::SurfDesc desc;
        desc.depth = [](glm::vec2 p) { return -0.05f * p.y; };
        water::Surf surf(std::move(desc));
        surf.update(waves, surface, glm::vec3(0.0f, 5.0f, -12.0f));
        scene.setWaterSurf(surf);
        const std::vector<Rgba8> with = renderOnce(device, *renderer, scene, view, *target);
        CHECK(surf.places().empty() && !scene.waterSurf(), "%zu steep places on a beach", surf.places().size());
        CHECK(!renderer->stats().waterSurf && renderer->stats().waterBursts == 0 &&
                  float(renderer->stats().waterBedLayers) == memory,
              "no surf on a beach: %u bursts, %u layers of the bed", renderer->stats().waterBursts,
              renderer->stats().waterBedLayers);
        CHECK(changed(before, with, 0) == 0, "the beach as it was: %d pixels differ", changed(before, with, 0));
    }
    {
        const Coast coast;
        Scene scene(device);
        REQUIRE(coast.build(scene, 8.0f), "the coast's meshes");
        const std::vector<Rgba8> before = renderOnce(device, *renderer, scene, view, *target);
        water::Surf surf = coast.surf();
        surf.update(waves, surface, glm::vec3(0.0f, 5.0f, -12.0f));
        CHECK(surf.places().size() > 10, "a wall has places: %zu", surf.places().size());
        scene.setWaterSurf(surf);
        renderer->setSettings(plainSettings(Water::Medium, false));
        const std::vector<Rgba8> off = renderOnce(device, *renderer, scene, view, *target);
        CHECK(!renderer->stats().waterSurf, "switched off");
        CHECK(changed(before, off, 0) == 0, "switched off, the sea as it was: %d pixels differ",
              changed(before, off, 0));
        renderer->setSettings(plainSettings(Water::Medium));
        const std::vector<Rgba8> on = renderOnce(device, *renderer, scene, view, *target);
        CHECK(renderer->stats().waterSurf && changed(before, on, 8) > 50, "switched on: %d pixels differ",
              changed(before, on, 8));
        scene.clearWaterSurf();
        const std::vector<Rgba8> cleared = renderOnce(device, *renderer, scene, view, *target);
        CHECK(!renderer->stats().waterSurf && changed(before, cleared, 0) == 0,
              "after clearWaterSurf the sea as it was: %d pixels differ", changed(before, cleared, 0));
    }
}

// A sea runs onto a wall: white water lies along its face and not out at sea, a lee leaves none of it, and the same
// seconds give the same picture.
QUENCH_TEST(renderer_water_surf_breaks_at_a_wall) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const Coast coast;
    Scene scene(device);
    REQUIRE(coast.build(scene, 11.0f), "the coast's meshes");
    const View view = fromAbove(46.0);
    const double kSeconds = 6.0;
    const std::vector<Rgba8> plain = renderOnce(device, *renderer, scene, view, *target);

    const Run open = runSea(device, *renderer, scene, coast, 11.0f, {}, view, kSeconds, *target);
    const Run again = runSea(device, *renderer, scene, coast, 11.0f, {}, view, kSeconds, *target);
    const Run lee = runSea(device, *renderer, scene, coast, 11.0f, allOver(0.03f), view, kSeconds, *target);
    scene.clearWaterSurf();
    const std::vector<Rgba8> still = renderOnce(device, *renderer, scene, view, *target);
    test::saveImages("surf_wall", {&plain, &open.picture, &lee.picture, &still}, kSize);

    // The rows of the picture: 0.4 m each, the face at z = 0.
    const float metres = 2.0f * 40.0f * std::tan(0.45f) / float(kSize);
    const auto rowOf = [&](float z) { return int((z + 12.0f) / metres + 0.5f * float(kSize)); };
    const auto whiter = [&](const std::vector<Rgba8>& with, const std::vector<Rgba8>& without, float from, float to) {
        int count = 0;
        for (int y = std::max(rowOf(from), 0); y < std::min(rowOf(to), int(kSize)); ++y)
            for (int x = 0; x < int(kSize); ++x) count += light(at(with, x, y)) > light(at(without, x, y)) + 25 ? 1 : 0;
        return count;
    };
    const int near = whiter(open.picture, plain, -5.0f, 0.0f), far = whiter(open.picture, plain, -31.0f, -24.0f);
    const int nearLee = whiter(lee.picture, still, -5.0f, 0.0f), repeated = changed(open.picture, again.picture, 0);
    const int darkened = changed(lee.picture, still, 12, 0, rowOf(-1.0f));
    std::printf("  %d blows in %.0f s, %u bursts and %u drops at the end; whiter pixels within 5 m of the wall %d, out "
                "at sea %d, in a lee of 3 %% %d with %d blows; run again %d pixels differ\n",
                open.blows, kSeconds, open.stats.waterBursts, open.stats.waterBurstDrops, near, far, nearLee, lee.blows,
                repeated);
    CHECK(open.stats.waterSurf, "drawn with surf");
    CHECK(open.blows > 0, "crests strike the wall: %d blows", open.blows);
    CHECK(near > 120, "white water at the wall: %d pixels", near);
    CHECK(far < near / 8, "the open sea is not whiter: %d pixels", far);
    CHECK(lee.blows == 0 && nearLee < near / 20, "nothing in the lee: %d blows, %d pixels", lee.blows, nearLee);
    CHECK(darkened < kPixels / 200, "the clear water of the lee and its bed as they were: %d pixels", darkened);
    CHECK(repeated == 0, "the same seconds, the same picture: %d pixels differ", repeated);
}

// The surf wets the stone as high as it comes, about as high as the finder tells the game, and only the stone of the
// sea's bed.
QUENCH_TEST(renderer_water_surf_wets_the_stone) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::Medium));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const Coast coast{.top = 9.0f};
    Scene scene(device);
    REQUIRE(coast.build(scene, 7.0f), "the coast's meshes");
    // A post of the same stone in front of the wall that is no part of the bed.
    const float kPostX = 3.6f, kPostFace = -1.9f;
    Result<MeshId> box = scene.addMesh(boxMesh({0.6f, 8.0f, 0.3f}).desc());
    REQUIRE(box, "%s", box.error().c_str());
    scene.addInstance({.mesh = *box,
                       .material = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.48f, 0.45f, 1), .roughness = 1}),
                       .transform = glm::translate(glm::mat4(1.0f), glm::vec3(kPostX, 0.0f, kPostFace + 0.3f))});
    // From the sea, level with the middle of the face: 11 m of it in the picture.
    const float kAway = 13.0f, kEye = 4.5f;
    const View view{.view = glm::lookAt(glm::vec3(0.0f, kEye, -kAway), glm::vec3(0.0f, kEye, 0.0f), glm::vec3(0, 1, 0)),
                    .fovY = 2.0f * std::atan(5.5f / kAway),
                    .nearPlane = 0.1f,
                    .time = 52.0};
    const Run run = runSea(device, *renderer, scene, coast, 7.0f, {}, view, 7.0, *target);
    const std::vector<Rgba8>& wet = run.picture;
    scene.clearWaterSurf();
    const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, view, *target);
    test::saveImages("surf_stone", {&wet, &dry}, kSize);

    // Seen from the sea, +x lies to the left: the post stands left of the middle.
    const auto column = [&](float x, float z) { return int((0.5f - x * kAway / (kAway + z) / 11.0f) * float(kSize)); };
    const auto darker = [&](int x, int y) { return light(at(wet, x, y)) < light(at(dry, x, y)) - 8; };
    const auto heightOf = [&](int y, float z) {
        return kEye + (0.5f - (float(y) + 0.5f) / float(kSize)) * 11.0f * (kAway + z) / kAway;
    };
    // The wet line of every column right of the post.
    float line = 0.0f, top = 0.0f, told = 0.0f;
    int columns = 0, high = 0, post = 0, places = 0;
    for (int x = column(kPostX - 0.8f, kPostFace) + 1; x < int(kSize); ++x, ++columns) {
        int y = 0;
        while (y < int(kSize) && !darker(x, y)) ++y;
        const float h = std::max(heightOf(y, 0.0f), 0.0f);
        line += h;
        top = std::max(top, h);
        for (y = 0; heightOf(y, 0.0f) > 7.0f; ++y) high += test::near(at(wet, x, y), at(dry, x, y), 0) ? 0 : 1;
    }
    line /= float(std::max(columns, 1));
    for (int x = column(kPostX + 0.5f, kPostFace); x < column(kPostX - 0.5f, kPostFace); ++x)
        for (int y = 0; heightOf(y, kPostFace) > 1.8f; ++y) post += darker(x, y) ? 1 : 0;
    for (const water::SurfPlace& place : run.places)
        if (place.out.y < -0.9f && place.position.x > -6.0f && place.position.x < 3.0f) {
            told += place.wet;
            ++places;
        }
    told /= float(std::max(places, 1));
    std::printf("  a breeze of 7 m/s: wet up to %.2f m on average, %.2f m at most; %d places of the finder say %.2f m; "
                "%d pixels changed over 7 m, %d darker on a post that is no part of the bed\n",
                double(line), double(top), places, double(told), high, post);
    CHECK(line > 0.5f && top < 6.0f, "the face is wet where the sea came: %.2f m, at most %.2f m", double(line),
          double(top));
    CHECK(places >= 2 && told > 0.6f * line && told < 2.0f * line, "the finder tells %.2f m, the picture shows %.2f m",
          double(told), double(line));
    CHECK(high == 0, "dry stone stays as it is: %d pixels", high);
    CHECK(post == 0, "what is no stone of the bed stays dry: %d pixels", post);
}

// What a blow throws up (Scene::burstWater) rises, falls back and is gone, with the same picture for the same age. What
// stands before it hides it, and from afar the blow is there without its drops.
QUENCH_TEST(renderer_water_burst_rises_and_falls) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings(Water::High));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(dimSky());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.6f),
                    .direction = glm::normalize(glm::vec3(0.25f, -1.0f, 0.35f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 1.0f;
    scene.setWater(desc);
    const auto from = [](float away, double time) {
        return View{.view = glm::lookAt(glm::vec3(0.0f, 4.0f, -away), glm::vec3(0.0f, 4.0f, 0.0f), glm::vec3(0, 1, 0)),
                    .fovY = 2.0f * std::atan(7.0f / away),
                    .nearPlane = 0.1f,
                    .time = time};
    };
    const float kAway = 30.0f, kFast = 9.0f;
    const double kStruck = 10.0;
    const WaterBurst burst{.position = glm::vec3(0.0f, 0.0f, 0.0f),
                           .out = {0.0f, -1.0f},
                           .halfLength = 2.5f,
                           .speed = kFast,
                           .volume = 3.0f,
                           .time = kStruck,
                           .seed = 5};
    const auto pair = [&](float away, double age, std::vector<Rgba8>& with, std::vector<Rgba8>& without) {
        scene.clearWaterSurf();
        without = renderOnce(device, *renderer, scene, from(away, kStruck + age), *target);
        scene.burstWater(burst);
        with = renderOnce(device, *renderer, scene, from(away, kStruck + age), *target);
    };
    // How high the water stands (m), by the highest row with some of it.
    const auto heightOf = [&](const std::vector<Rgba8>& with, const std::vector<Rgba8>& without) {
        for (int y = 0; y < int(kSize); ++y) {
            int count = 0;
            for (int x = 0; x < int(kSize); ++x) count += light(at(with, x, y)) > light(at(without, x, y)) + 12 ? 1 : 0;
            if (count >= 3) return 4.0f + (0.5f - float(y) / float(kSize)) * 14.0f;
        }
        return 0.0f;
    };
    std::vector<Rgba8> with, without, atTop;
    float heights[7] = {};
    const double ages[7] = {0.1, 0.3, 0.6, 0.9, 1.3, 1.8, 2.3};
    for (int i = 0; i < 7; ++i) {
        pair(kAway, ages[i], with, without);
        heights[i] = heightOf(with, without);
        if (i == 2) atTop = with;
        if (i == 1)
            CHECK(renderer->stats().waterBursts == 1 && renderer->stats().waterBurstDrops > 1000,
                  "one burst with its drops: %u, %u", renderer->stats().waterBursts, renderer->stats().waterBurstDrops);
    }
    const float highest = *std::max_element(heights, heights + 7);
    std::printf("  thrown with %.0f m/s: %.1f, %.1f, %.1f, %.1f, %.1f, %.1f, %.1f m after 0.1 to 2.3 s\n",
                double(kFast), double(heights[0]), double(heights[1]), double(heights[2]), double(heights[3]),
                double(heights[4]), double(heights[5]), double(heights[6]));
    CHECK(heights[0] < heights[1] && heights[1] < heights[2], "it rises");
    CHECK(highest > 2.0f && highest < kFast * kFast / 19.62f + 0.6f, "no higher than its speed: %.1f m",
          double(highest));
    CHECK(heights[6] < 0.6f * highest, "it falls back: %.1f m of %.1f", double(heights[6]), double(highest));
    pair(kAway, 0.6, with, without);
    CHECK(changed(with, atTop, 0) == 0, "the same age, the same water: %d pixels", changed(with, atTop, 0));
    pair(kAway, 6.0, with, without);
    CHECK(changed(with, without, 0) == 0 && renderer->stats().waterBursts == 0, "gone: %d pixels",
          changed(with, without, 0));

    // From 15 times as far, in a picture of the same size: as much white water, and no drops.
    pair(kAway, 0.5, with, without);
    const int near = changed(with, without, 12);
    pair(kAway * 15.0f, 0.5, with, without);
    const int far = changed(with, without, 12);
    CHECK(renderer->stats().waterBursts == 1 && renderer->stats().waterBurstDrops == 0, "no drops from afar: %u, %u",
          renderer->stats().waterBursts, renderer->stats().waterBurstDrops);
    CHECK(far > near / 2 && far < near * 2, "the same blow from %.0f m: %d pixels, from %.0f m %d",
          double(kAway * 15.0f), far, double(kAway), near);

    // A wall before it, and the setting.
    Result<MeshId> box = scene.addMesh(boxMesh({9.0f, 9.0f, 0.5f}).desc());
    REQUIRE(box, "%s", box.error().c_str());
    const InstanceId wall =
        scene.addInstance({.mesh = *box,
                           .material = scene.addMaterial({.baseColor = glm::vec4(0.2f, 0.2f, 0.2f, 1), .roughness = 1}),
                           .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -6.0f))});
    pair(kAway, 0.5, with, without);
    CHECK(changed(with, without, 0) == 0, "hidden behind a wall: %d pixels", changed(with, without, 0));
    scene.setVisible(wall, false);
    renderer->setSettings(plainSettings(Water::High, false));
    pair(kAway, 0.5, with, without);
    CHECK(changed(with, without, 0) == 0 && renderer->stats().waterBursts == 0, "switched off: %d pixels",
          changed(with, without, 0));
}

// Any number of blows costs no more than the quality level's share of them, and temporal anti-aliasing does not keep
// what flew through the picture.
QUENCH_TEST(renderer_water_burst_budget) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings(Water::Medium);
    settings.antiAliasing = AntiAliasing::Taa;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(dimSky());
    scene.addLight({.type = LightType::Directional,
                    .color = glm::vec3(2.6f),
                    .direction = glm::normalize(glm::vec3(0.25f, -1.0f, 0.35f))});
    water::WaterDesc desc;
    desc.sea.windSpeed = 1.0f;
    scene.setWater(desc);
    View view{.view = glm::lookAt(glm::vec3(0.0f, 4.0f, -30.0f), glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0, 1, 0)),
              .fovY = 0.9f,
              .nearPlane = 0.1f,
              .time = 10.0};
    std::vector<Rgba8> calm;
    for (int i = 0; i < 8; ++i) calm = renderOnce(device, *renderer, scene, view, *target); // the clock stands still
    for (int i = 0; i < 200; ++i)
        scene.burstWater({.position = glm::vec3(-10.0f + 1.3f * float(i % 16), 0.0f, 0.4f * float(i % 7)),
                          .out = {0.0f, -1.0f},
                          .halfLength = 2.0f,
                          .speed = 8.0f,
                          .volume = 2.0f,
                          .time = 9.6,
                          .seed = std::uint32_t(i)});
    const std::vector<Rgba8> full = renderOnce(device, *renderer, scene, view, *target);
    const RenderStats stats = renderer->stats();
    std::printf("  200 blows at Medium: %u drawn with %u drops\n", stats.waterBursts, stats.waterBurstDrops);
    CHECK(stats.waterBursts > 10 && stats.waterBursts <= 24, "%u bursts drawn of 200", stats.waterBursts);
    CHECK(stats.waterBurstDrops > 1000 && stats.waterBurstDrops <= 32000, "%u drops", stats.waterBurstDrops);
    CHECK(changed(full, calm, 12) > kPixels / 20, "in the picture: %d pixels", changed(full, calm, 12));
    scene.clearWaterSurf();
    const std::vector<Rgba8> after = renderOnce(device, *renderer, scene, view, *target);
    CHECK(changed(after, calm, 2) == 0, "nothing of them stays in the history: %d pixels", changed(after, calm, 2));
}
