// The standard frame on the GPU: small offscreen renders of procedural scenes, checked by their pixels.

#include "GpuTest.h"

#include <quench/render/Daylight.h>
#include <quench/render/Decals.h>
#include <quench/render/MeshBuilder.h>
#include <quench/render/MeshStream.h>
#include <quench/render/Projection.h>
#include <quench/render/Renderer.h>
#include <quench/render/ToneMap.h>

#include <render_leaf_shaders.h>
#include <render_local_shaders.h>
#include <render_sway_shaders.h>
#include <render_test_hits_shaders.h>
#include <render_test_shaders.h>

#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace quench;
using namespace quench::render;
using test::Rgba8;

namespace {

constexpr std::uint32_t kSize = 64;

Result<gpu::Texture> makeTarget(gpu::Device& device, gpu::TextureFormat format = gpu::TextureFormat::Rgba8Unorm) {
    return device.createTexture({.format = format,
                                 .usage = gpu::TextureUsage::ColorTarget,
                                 .width = kSize,
                                 .height = kSize,
                                 .name = "render test target"});
}

// Settings without anything that varies between frames or blurs across pixels.
RenderSettings plainSettings() {
    RenderSettings s;
    s.antiAliasing = AntiAliasing::None;
    s.bloom = false;
    s.shadowCascades = 0;
    s.vignette = 0.0f;
    s.dither = false;
    return s;
}

std::vector<Rgba8> renderOnce(gpu::Device& device, Renderer& renderer, Scene& scene, const View& view,
                              const gpu::Texture& target) {
    gpu::CommandBuffer commands = device.acquireCommandBuffer();
    renderer.render(scene, view, commands, target);
    CHECK(commands.submit(), "submit");
    return test::readRgba8(device, target);
}

View lookAt(glm::vec3 eye, glm::vec3 at, glm::vec3 up = glm::vec3(0, 1, 0)) {
    return {.view = glm::lookAt(eye, at, up), .fovY = 0.9f, .nearPlane = 0.1f};
}

std::vector<Rgba8> settle(gpu::Device& device, Renderer& renderer, Scene& scene, const View& view,
                          const gpu::Texture& target, int frames) {
    std::vector<Rgba8> pixels;
    for (int frame = 0; frame < frames; ++frame) pixels = renderOnce(device, renderer, scene, view, target);
    return pixels;
}

// The pixel a world point lands on (the renderer's projection, square target).
glm::ivec2 pixelOf(const View& view, glm::vec3 p) {
    const glm::vec4 c = reversedPerspective(view.fovY, 1.0f, view.nearPlane) * view.view * glm::vec4(p, 1.0f);
    const glm::vec2 ndc = glm::vec2(c) / c.w;
    return {int((ndc.x * 0.5f + 0.5f) * float(kSize)), int((0.5f - ndc.y * 0.5f) * float(kSize))};
}

Rgba8 at(const std::vector<Rgba8>& pixels, glm::ivec2 p) { return pixels[std::size_t(p.y) * kSize + std::size_t(p.x)]; }
int sum(Rgba8 c) { return c.r + c.g + c.b; }

MeshId addMesh(Scene& scene, const MeshData& data) {
    Result<MeshId> mesh = scene.addMesh(data.desc());
    CHECK(mesh, "mesh: %s", mesh.error().c_str());
    return mesh ? *mesh : MeshId{};
}

LightId addSun(Scene& scene, glm::vec3 direction) {
    return scene.addLight({.type = LightType::Directional, .color = glm::vec3(5.0f), .direction = direction});
}

// The shadow scenes below: a 20 m ground seen from 9 m above, a sun from 45 degrees toward +x, so a caster 2 m up
// shadows the ground 2 m toward +x, and a 2 m square panel 2 m up (its texture u runs along +x).
RenderSettings shadowSettings() {
    RenderSettings s = plainSettings();
    s.shadowCascades = 2;
    s.shadowMapSize = 512;
    s.shadowDistance = 30.0f;
    return s;
}

const View kTopView = lookAt(glm::vec3(0, 9.0f, 0), glm::vec3(0), glm::vec3(0, 0, -1));
const glm::vec3 kSunDown = glm::normalize(glm::vec3(1.0f, -1.0f, 0.0f));
const glm::mat4 kPanelPlace = glm::translate(glm::mat4(1.0f), {0, 2.0f, 0});

// Only the sun lights the scene: no ambient, sky or sun disc, so a pixel's scene value is the sun's light on it.
Environment sunOnly() {
    Environment e;
    e.skyAmbient = e.groundAmbient = glm::vec3(0.0f);
    e.skyZenith = e.skyHorizon = e.skyGround = e.sunGlow = e.sunDisc = glm::vec3(0.0f);
    e.atmosphere = 0.0f;
    return e;
}

// The scene value (exposure 1) per channel of an 8-bit UNORM pixel, through the inverse of the default curve (ACES,
// per channel) and the target's gamma 2.2.
glm::vec3 sceneValue(Rgba8 c) {
    const float channels[3] = {float(c.r), float(c.g), float(c.b)};
    glm::vec3 out(0.0f);
    for (int i = 0; i < 3; ++i) {
        const float display = std::pow(channels[i] / 255.0f, 2.2f);
        float lo = 0.0f, hi = 64.0f;
        for (int k = 0; k < 40; ++k) {
            const float mid = 0.5f * (lo + hi);
            (toneMapSdr(ToneCurve::Aces, glm::vec3(mid)).r < display ? lo : hi) = mid;
        }
        out[i] = 0.5f * (lo + hi);
    }
    return out;
}

// A 16 x 16 RGBA8 texture: transparent where u < 0.5, opaque white elsewhere.
std::vector<std::byte> halfCutPixels() {
    std::vector<std::byte> pixels(16 * 16 * 4, std::byte{255});
    for (std::size_t y = 0; y < 16; ++y)
        for (std::size_t x = 0; x < 8; ++x) pixels[(y * 16 + x) * 4 + 3] = std::byte{0};
    return pixels;
}

} // namespace

QUENCH_TEST(renderer_draws_surfaces_over_the_sky) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId red = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.05f, 0.05f, 1.0f)});
    scene.addInstance({.mesh = box, .material = red});
    addSun(scene, glm::vec3(-0.3f, -1.0f, -0.5f));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 1.5f, 3.0f), glm::vec3(0));
    const std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
    const Rgba8 center = at(pixels, pixelOf(view, glm::vec3(0, 0.5f, 0)));
    const Rgba8 sky = at(pixels, {kSize / 2, 1});
    CHECK(center.r > 2 * center.b && center.r > 60, "the box is red: %d %d %d", center.r, center.g, center.b);
    CHECK(sky.b > sky.r && sky.b > 100, "the sky is blue: %d %d %d", sky.r, sky.g, sky.b);
    const RenderStats& stats = renderer->stats();
    CHECK(stats.instances == 1 && stats.draws == 1 && stats.renderWidth == kSize, "stats: %u instances, %u draws",
          stats.instances, stats.draws);
}

// Cut-outs draw after every solid: behind drawn ground a leaf fails the depth test before it is shaded. Of two equal
// boxes in one place the later one shows, here the one whose material came first.
// Stripes that run away from the eye on a floor seen at a shallow angle: only a filter with taps along the pixel's
// footprint keeps them apart, and the game's choice may change between frames.
QUENCH_TEST(renderer_texture_filter) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    std::vector<std::byte> pixels(256 * 256 * 4, std::byte{255});
    for (std::size_t y = 0; y < 256; ++y)
        for (std::size_t x = 0; x < 256; ++x)
            for (std::size_t c = 0; c < 3; ++c) pixels[(y * 256 + x) * 4 + c] = std::byte(x / 8 % 2 ? 255 : 0);
    const auto stripes = scene.addTexture({.width = 256, .height = 256, .pixels = pixels, .name = "stripes"});
    REQUIRE(stripes, "%s", stripes.error().c_str());
    MeshData floor = planeMesh(glm::vec2(40.0f));
    for (auto& v : floor.vertices) v.uv = {v.position.x / 8.0f, v.position.z / 8.0f};
    MaterialDesc material{.roughness = 1.0f};
    material.textures[0] = *stripes;
    const MaterialId m = scene.addMaterial(material);
    scene.addInstance({.mesh = addMesh(scene, floor), .material = m});
    addSun(scene, {0.0f, -1.0f, 0.0f});
    const View view = lookAt({0, 0.5f, 0}, {0, 0.0f, -5.0f});
    // How much neighbours along the rows differ on the floor some 4 to 8 m away.
    const auto contrast = [&](RenderSettings s) {
        renderer->setSettings(s);
        const auto image = renderOnce(device, *renderer, scene, view, *target);
        const int far = pixelOf(view, {0, 0, -8.0f}).y, near = pixelOf(view, {0, 0, -4.0f}).y;
        double total = 0.0;
        for (int y = far; y <= near; ++y)
            for (int x = 1; x < int(kSize); ++x) total += std::abs(sum(at(image, {x, y})) - sum(at(image, {x - 1, y})));
        return total / double((near - far + 1) * int(kSize - 1));
    };
    RenderSettings s = plainSettings();
    s.sky = false;
    s.textureFilter = TextureFilter::Trilinear;
    const double trilinear = contrast(s);
    CHECK(renderer->stats().textureAnisotropy == 1.0f, "trilinear: anisotropy %g",
          double(renderer->stats().textureAnisotropy));
    s.textureFilter = TextureFilter::Anisotropic;
    s.textureAnisotropy = 4.0f;
    const double four = contrast(s);
    s.textureAnisotropy = 16.0f;
    const double sixteen = contrast(s);
    CHECK(renderer->stats().textureAnisotropy == 16.0f, "anisotropy %g", double(renderer->stats().textureAnisotropy));
    std::printf("contrast: trilinear %.1f, 4x %.1f, 16x %.1f\n", trilinear, four, sixteen);
    CHECK(four > trilinear + 1.0 && sixteen > four + 1.0, "trilinear %.1f, 4x %.1f, 16x %.1f", trilinear, four,
          sixteen);
    // A bias reads another level where the device has one, and is ignored elsewhere.
    s.textureFilter = TextureFilter::Trilinear;
    s.textureMipBias = -1.0f;
    const double sharper = contrast(s);
    const bool biased = device.caps().samplerLodBias;
    CHECK(renderer->stats().textureMipBias == (biased ? -1.0f : 0.0f), "bias %g",
          double(renderer->stats().textureMipBias));
    CHECK(biased ? sharper > trilinear + 1.0 : std::abs(sharper - trilinear) < 0.5, "bias: %.1f from %.1f", sharper,
          trilinear);
    // The upscaler's share only with a temporal upscaler below full size.
    s.textureMipBias = 0.0f;
    s.textureUpscaleBias = true;
    contrast(s);
    CHECK(renderer->stats().textureMipBias == 0.0f, "no bias at full size");
    s.renderScale = 0.5f;
    contrast(s);
    CHECK(renderer->stats().textureMipBias == 0.0f, "no bias with bilinear upscaling");
    s.upscaling = Upscaling::Temporal;
    contrast(s);
    const bool temporal = renderer->effects().upscaling == Upscaling::Temporal;
    CHECK(renderer->stats().textureMipBias == (biased && temporal ? -1.0f : 0.0f), "with a temporal upscaler: %g",
          double(renderer->stats().textureMipBias));
}

QUENCH_TEST(renderer_cutouts_after_solids) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.sky = false;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const glm::vec4 black(0, 0, 0, 1);
    const MaterialId leaf = scene.addMaterial({.baseColor = black, .emissive = {0, 1, 0}, .alphaCutoff = 0.5f});
    const MaterialId wall = scene.addMaterial({.baseColor = black, .emissive = {1, 0, 0}});
    scene.addInstance({.mesh = box, .material = leaf});
    scene.addInstance({.mesh = box, .material = wall});
    const auto pixels = renderOnce(device, *renderer, scene, lookAt({0, 0, 3}, {0, 0, 0}), *target);
    const Rgba8 p = at(pixels, glm::ivec2(kSize / 2));
    CHECK(p.g > 200 && p.r < 60, "the cut-out is drawn last: %d %d %d", p.r, p.g, p.b);
}

// Many triangles of cut-outs get a pass of their own after the solids. The picture is the same as from one pass, with
// what is drawn before and after them: solids, the sky and glass. A few levels are left to the GPU, whose screen
// derivatives at the edges of triangles can depend on what else a pass draws.
QUENCH_TEST(renderer_plant_pass) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    const MeshId crown = addMesh(scene, sphereMesh(0.6f, 100, 200));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MeshId pane = addMesh(scene, planeMesh(glm::vec2(0.5f)));
    const MaterialId leaf = scene.addMaterial({.baseColor = {0.1f, 0.6f, 0.1f, 1}, .alphaCutoff = 0.5f});
    const MaterialId wall = scene.addMaterial({.baseColor = {0.7f, 0.3f, 0.2f, 1}});
    const MaterialId glass =
        scene.addMaterial({.baseColor = glm::vec4(0.5f), .blend = BlendMode::AlphaBlend, .doubleSided = true});
    addSun(scene, glm::normalize(glm::vec3(1, -1, -1)));
    scene.addInstance({.mesh = box, .material = wall, .transform = glm::translate(glm::mat4(1), {0.5f, 0, 0})});
    scene.addInstance({.mesh = pane,
                       .material = glass,
                       .transform = glm::rotate(glm::translate(glm::mat4(1), {-0.4f, 0, 1}), 1.5f, {1, 0, 0})});
    // Equal crowns in one place: more triangles, no other picture.
    std::vector<InstanceId> crowns;
    for (int i = 0; i < 40; ++i) crowns.push_back(scene.addInstance({.mesh = crown, .material = leaf}));
    const View view = lookAt({0, 0.5f, 3}, {0, 0, 0});
    const auto own = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().plantPass, "1.6 million triangles have a pass of their own");
    for (std::size_t i = 1; i < crowns.size(); ++i) scene.setVisible(crowns[i], false);
    const auto shared = renderOnce(device, *renderer, scene, view, *target);
    CHECK(!renderer->stats().plantPass, "one crown shares the pass of the solids");
    int most = 0;
    for (std::size_t i = 0; i < own.size(); ++i)
        most = std::max({most, std::abs(own[i].r - shared[i].r), std::abs(own[i].g - shared[i].g),
                         std::abs(own[i].b - shared[i].b)});
    CHECK(most <= 8, "the same picture, %d levels apart", most);
}

QUENCH_TEST(renderer_distance_detail) {
    DistanceDetail d;
    CHECK(!d.blur && !d.reduced(150.f, 150.f, 200.f, false) && d.motion(150.f) == 1.f, "neutral defaults");
    d = {.start = 30.f, .end = 90.f, .blur = true, .lodScale = .6f, .stopMotion = true};
    CHECK(d.motion(20.f) == 1.f && d.motion(60.f) == .5f && d.motion(91.f) == 0.f, "smooth rest");
    CHECK(d.reduced(150.f, 150.f, 200.f, false), "earlier mesh switch");
    CHECK(!d.reduced(110.f, 110.f, 200.f, false) && d.reduced(110.f, 110.f, 200.f, true), "dead band");
    d.end = d.start;
    CHECK(!d.valid() && d.motion(150.f) == 1.f && !d.reduced(150.f, 150.f, 200.f, false), "empty range");
}

QUENCH_TEST(renderer_distance_blur_preserves_foreground) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings();
    settings.sky = false;
    settings.clearColor = glm::vec3(0.f);
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const auto panel = [&](float x, float depth, glm::vec3 emission) {
        const auto mesh = addMesh(scene, boxMesh({0.04f * depth, 0.3f * depth, .01f}));
        const auto mat = scene.addMaterial({.baseColor = glm::vec4(0, 0, 0, 1), .emissive = emission});
        scene.addInstance(
            {.mesh = mesh, .material = mat, .transform = glm::translate(glm::mat4(1), {x * depth, 0, -depth})});
    };
    panel(-.18f, 3.f, {1, 0, 0});
    panel(.18f, 60.f, {0, 1, 0});
    const View view = lookAt({0, 0, 0}, {0, 0, -1});
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const auto sharp = renderOnce(device, *renderer, scene, view, *target);
    settings.distanceDetail = {.start = 10.f, .end = 50.f, .blur = true};
    renderer->setSettings(settings);
    const auto soft = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(sharp.size() == kSize * kSize && sharp.size() == soft.size(), "both captures");
    int red = 0, green = 0, spill = 0, loss = 0;
    for (int x = 0; x < int(kSize); ++x) {
        const auto a = at(sharp, {x, 32}), b = at(soft, {x, 32});
        if (a.r > 100) ++red;
        if (a.g > 100) ++green;
        if (a.g == 0 && b.g > 10) ++spill;
        if (a.g > b.g + 5) ++loss;
        // The entire left half, including black pixels bordering the foreground panel.
        if (x < int(kSize / 2)) CHECK(a.r == b.r && a.g == b.g && a.b == b.b, "foreground changed at %d", x);
    }
    CHECK(red > 2 && green > 2 && spill >= 2 && loss >= 2, "visible panels %d %d, blurred edges %d %d", red, green,
          spill, loss);
}

QUENCH_TEST(renderer_occlusion_keeps_shadow_and_openings) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings();
    settings.shadowCascades = 2;
    settings.shadowMapSize = 256;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    auto wall = addMesh(scene, boxMesh({1, 1, 0.05f}));
    auto box = addMesh(scene, boxMesh(glm::vec3(0.2f)));
    auto mat = scene.addMaterial({});
    scene.addInstance({.mesh = wall, .material = mat});
    auto move = [&](float x, float z) { return glm::translate(glm::mat4(1), {x, 0, z}); };
    scene.addInstance({.mesh = box, .material = mat, .transform = move(0, -2)});
    scene.addInstance({.mesh = box, .material = mat, .transform = move(1.35f, -2)});
    scene.addInstance({.mesh = box, .material = mat, .transform = move(0, 1)});
    addSun(scene, {0, -1, 0});
    const auto view = lookAt({0, 0, 5}, {0, 0, 0});
    const Occluder panel{{0, 0, 0}, {0.99f, 0, 0}, {0, 0.99f, 0}};
    scene.setOccluders({&panel, 1});
    auto original = renderOnce(device, *renderer, scene, view, *target);
    const auto casters = renderer->stats().shadowInstances;
    settings.occlusionCulling = true;
    renderer->setSettings(settings);
    auto pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().occluded == 1 && renderer->stats().instances == 3, "only the hidden box");
    CHECK(renderer->stats().shadowInstances == casters, "camera occlusion does not change casters");
    CHECK(!std::memcmp(original.data(), pixels.data(), kSize * kSize * sizeof(Rgba8)), "identical pixels");
    renderOnce(device, *renderer, scene, lookAt({0, 0, 0.06f}, {0, 0, -1}), *target);
    CHECK(!renderer->stats().occluded, "wall crossed near plane");
    scene.setOccluders({});
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(!renderer->stats().occluded, "wall removed");
}

QUENCH_TEST(renderer_sun_caster_culling) {
    QUENCH_GPU_DEVICE(device);
    auto settings = shadowSettings();
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!renderer->effects().shadowCascades) QUENCH_SKIP("no shadow maps");
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    auto ground = addMesh(scene, planeMesh(glm::vec2(10)));
    auto box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    auto mat = scene.addMaterial({});
    scene.addInstance({.mesh = ground, .material = mat, .castsShadows = false});
    // Both boxes are outside the top view. Only the left one's shadow lands in view at x = -3.
    for (float x : {-6.f, 6.f})
        scene.addInstance({.mesh = box, .material = mat, .transform = glm::translate(glm::mat4(1), {x, 3, 0})});
    addSun(scene, kSunDown);
    auto frame = [&] { return renderOnce(device, *renderer, scene, kTopView, *target); };
    const auto culled = frame();
    const auto used = renderer->stats().shadowInstances;
    settings.shadowCasterCulling = false;
    renderer->setSettings(settings);
    const auto full = frame();
    const auto count = renderer->stats().shadowInstances;
    CHECK(used < count, "skip the down-sun box");
    CHECK(!std::memcmp(full.data(), culled.data(), kSize * kSize * sizeof(Rgba8)), "keep the offscreen shadow");
    CHECK(sum(at(culled, pixelOf(kTopView, {-3, 0, 0}))) < sum(at(culled, pixelOf(kTopView, {0, 0, 0}))),
          "shadow visible on the ground");
    settings.shadowCasterCulling = true;
    renderer->setSettings(settings);
    auto surface = renderer->addSurface({.vertexShader = shaders::render_test.find("surface_vs"),
                                         .fragmentShader = shaders::render_test.find("surface_fs")});
    REQUIRE(surface, "custom receiver");
    auto receiver = scene.addMaterial({.surface = *surface});
    auto id = scene.addInstance({.mesh = ground, .material = receiver, .castsShadows = false});
    frame();
    CHECK(renderer->stats().shadowInstances == count, "unknown receiver footprint protects standard casters");
    settings.shadowCasterPadding = 0.f;
    renderer->setSettings(settings);
    frame();
    CHECK(renderer->stats().shadowInstances == used, "explicit allowance enables custom receivers");
    scene.removeInstance(id);
    settings.shadowCasterPadding = 10.f;
    renderer->setSettings(settings);
    frame();
    CHECK(renderer->stats().shadowInstances == count, "motion allowance keeps both boxes");
}

QUENCH_TEST(renderer_shadow_cache_and_proxy) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings();
    settings.shadowCasterCulling = false; // exercise both cascades even where no receiver samples the first
    settings.shadowCascades = 2;
    settings.shadowDistance = 30;
    settings.shadowMapSize = 256;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!renderer->effects().shadowCascades) QUENCH_SKIP("no shadow maps");
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    auto ground = addMesh(scene, planeMesh(glm::vec2(10)));
    auto box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    auto proxy = addMesh(scene, planeMesh(glm::vec2(0.5f)));
    auto mat = scene.addMaterial({});
    scene.addInstance({.mesh = ground, .material = mat});
    const auto moving =
        scene.addInstance({.mesh = box, .material = mat, .transform = glm::translate(glm::mat4(1), {0, 1.5f, 0})});
    auto cutout = scene.addMaterial({.alphaCutoff = 0.5f});
    scene.addInstance({.mesh = box, .material = cutout, .transform = glm::translate(glm::mat4(1), {2, 1.5f, 0})});
    addSun(scene, glm::normalize(glm::vec3(1, -1, 0)));
    const auto view = lookAt({0, 9, 0}, {0, 0, 0}, {0, 0, -1});
    auto frame = [&] { return renderOnce(device, *renderer, scene, view, *target); };
    auto baseline = frame();
    const auto triangles = renderer->stats().shadowTriangles;
    settings.cacheStaticShadows = true;
    renderer->setSettings(settings);
    frame();
    frame();
    auto cached = frame();
    CHECK(renderer->stats().cachedShadowInstances == 4 && renderer->stats().shadowInstances == 2,
          "two static and one cutout per cascade");
    CHECK(!std::memcmp(baseline.data(), cached.data(), kSize * kSize * sizeof(Rgba8)), "static and live shadows");
    settings.renderScale = 0.75f;
    renderer->setSettings(settings);
    frame();
    CHECK(renderer->stats().cachedShadowInstances == 4, "camera resize keeps independent sun maps");
    settings.renderScale = 1.f;
    renderer->setSettings(settings);
    auto restored = frame();
    CHECK(renderer->stats().cachedShadowInstances == 4 &&
              !std::memcmp(restored.data(), cached.data(), kSize * kSize * sizeof(Rgba8)),
          "scale round trip preserves shadows");
    settings.shadowMapSize = 512;
    renderer->setSettings(settings);
    frame();
    CHECK(!renderer->stats().cachedShadowInstances, "new sun map size invalidates cached depth");
    settings.shadowMapSize = 256;
    renderer->setSettings(settings);
    frame();
    frame();
    frame();
    scene.setTransform(moving, glm::translate(glm::mat4(1), {-2, 1.5f, 0}));
    auto changed = frame();
    CHECK(!renderer->stats().cachedShadowInstances, "transform invalidation");
    CHECK(std::memcmp(changed.data(), cached.data(), kSize * kSize * sizeof(Rgba8)) != 0, "new position visible");
    scene.setShadowMesh(box, proxy, 0.001f);
    settings.shadowLod = true;
    settings.cacheStaticShadows = false;
    renderer->setSettings(settings);
    frame();
    CHECK(renderer->stats().shadowProxies == 1 && renderer->stats().shadowTriangles < triangles,
          "only far opaque shadow");
    settings.shadowLodMinDepth = 30.f;
    renderer->setSettings(settings);
    frame();
    CHECK(!renderer->stats().shadowProxies, "protect receiver depth");
    settings.shadowLodMinDepth = 0.f;
    renderer->setSettings(settings);
    scene.removeMesh(proxy);
    frame();
    CHECK(!renderer->stats().shadowProxies && renderer->stats().shadowTriangles == triangles, "stale proxy falls back");
    // Small casters leave the cascades beyond the first: the two boxes, not the ground.
    settings.shadowLod = false;
    renderer->setSettings(settings);
    frame();
    const auto casters = renderer->stats().shadowInstances;
    settings.shadowCasterMinSize = 0.5f;
    renderer->setSettings(settings);
    frame();
    CHECK(renderer->stats().shadowInstances + 2 == casters, "%u casters, %u without the small ones", casters,
          renderer->stats().shadowInstances);
}

QUENCH_TEST(renderer_cluster_page_feedback) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings();
    settings.clusterLodErrorPixels = 1.5f;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    JobSystem jobs({.workerThreads = 0});
    MeshStream stream(scene, jobs, {.maxPending = 1});
    auto data = boxMesh(glm::vec3(1));
    auto mesh = scene.addMesh(data.desc());
    REQUIRE(mesh, "base mesh");
    auto mat = scene.addMaterial({});
    const auto make = [&] { return scene.addInstance({.mesh = *mesh, .material = mat}); };
    const auto a = make(), b = make(), c = make();
    stream.bindCluster(a, {.radius = 1, .error = .12f});
    stream.bindCluster(b, {.radius = 1, .error = .3f});
    stream.bindCluster(c, {.radius = 1, .error = .01f});
    const auto low = stream.add([&] { return std::vector<MeshStream::Part>{{data}}; });
    const auto high = stream.add([&] { return std::vector<MeshStream::Part>{{data}}; });
    CHECK(!stream.requestCluster(low, a), "no demand before the first view");
    auto frame = [&](float distance) {
        renderOnce(device, *renderer, scene, lookAt({0, 0, distance}, {0, 0, 0}), *target);
    };
    frame(5);
    auto submit = [&] {
        CHECK(stream.requestCluster(low, a), "root must refine");
        CHECK(stream.requestCluster(high, b), "larger projected error");
        CHECK(stream.requestCluster(high, a), "another placement shares the request");
        CHECK(!stream.requestCluster(high, c), "a shared page does not force all placements to refine");
        stream.update();
    };
    submit();
    CHECK(stream.stats().wanted == 2 && stream.stats().pending == 1, "deduplicated and bounded");
    jobs.waitAll();
    frame(5);
    submit();
    CHECK(stream.meshes(low).empty() && !stream.meshes(high).empty(), "largest error first");
    jobs.waitAll();
    renderOnce(device, *renderer, scene, lookAt({0, 0, 5}, {0, 0, 10}), *target);
    CHECK(!stream.requestCluster(low, a) && !stream.requestCluster(high, b), "camera turned away");
    stream.update();
    CHECK(!stream.stats().bytes && !stream.stats().pending && stream.stats().uploads == 1, "discard stale job");
    frame(40);
    CHECK(!stream.requestCluster(high, b), "far root uses fallback");
    settings.clusterLodErrorPixels = 0;
    renderer->setSettings(settings);
    frame(40);
    CHECK(stream.requestCluster(high, b), "full detail when simplification is disabled");
    scene.setVisible(b, false);
    scene.setVisible(b, true);
    CHECK(!stream.requestCluster(high, b), "hide invalidates selection");
    scene.removeInstance(a);
    const auto replacement = make();
    CHECK(stream.requestCluster(low, c), "a moved root keeps its owner after compaction");
    scene.setTransform(c, glm::translate(glm::mat4(1), glm::vec3(0, 0, 50)));
    CHECK(!stream.requestCluster(low, c), "transform invalidates feedback");
    frame(40);
    CHECK(!stream.requestCluster(low, c), "root moved behind the camera");
    stream.bindCluster(b, {});
    scene.setTransform(c, glm::mat4(1));
    frame(40);
    CHECK(stream.requestCluster(low, c) && !stream.requestCluster(high, b), "detach and reindex");
    CHECK(!stream.requestCluster(low, a) && !stream.requestCluster(low, replacement), "no stale slot feedback");
}

QUENCH_TEST(renderer_cluster_page_branch) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings();
    settings.clusterLodErrorPixels = 1.f;
    settings.gpuClusterLod = settings.gpuDrivenClusters = settings.clusterCulling = true;
    settings.clusterLodHiZ = false;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "renderer");
    auto target = makeTarget(device);
    REQUIRE(target, "target");
    Scene scene(device);
    JobSystem jobs({.workerThreads = 0});
    MeshStream stream(scene, jobs, {.maxPending = 1});
    auto data = boxMesh(glm::vec3(.5f));
    auto mesh = scene.addMesh(data.desc());
    REQUIRE(mesh, "fallback");
    auto mat = scene.addMaterial({});
    auto root = scene.addInstance({.mesh = *mesh, .material = mat});
    auto parent = stream.add([data] { return std::vector<MeshStream::Part>{{data}, {data}}; });
    auto leaf = [data] { return std::vector<MeshStream::Part>{{data}}; };
    const MeshStream::Child children[] = {{{.center = {-.2f, 0, 0}, .radius = .3f, .error = .2f}, stream.add(leaf)},
                                          {{.center = {.2f, 0, 0}, .radius = .3f, .error = .0001f}, stream.add(leaf)}};
    stream.bindCluster(root, {.radius = 1, .error = .5f}, false, parent);
    const auto frame = [&] {
        renderOnce(device, *renderer, scene, lookAt({0, 0, 5}, {0, 0, 0}), *target);
        stream.update();
        auto split = stream.updateBranch(root, parent, children);
        jobs.waitAll();
        return split;
    };
    CHECK(!frame(), "fallback while first request is in flight");
    for (int i = 0; i < 8; i++) frame();
    REQUIRE(stream.meshes(parent).size() == 2, "both child proxies available");
    CHECK(stream.stats().splits == 1 && stream.stats().refinements == 1, "one independent refinement");
    CHECK(stream.meshes(children[0].id).size() == 1 && stream.meshes(children[1].id).empty(),
          "other child stays coarse");
    scene.setVisible(root, false);
    CHECK(!frame(), "collapse hidden parent");
    for (int i = 0; i < 4; i++) frame();
    CHECK(stream.stats().bytes == 0, "child meshes evicted");
    scene.setVisible(root, true);
    for (int i = 0; i < 8; i++) frame();
    CHECK(stream.stats().splits == 2, "return to a collapsed branch");
    scene.removeInstance(root);
    stream.update();
    CHECK(stream.stats().bytes == 0 && !stream.stats().failures, "recursive removal releases published meshes");
}

QUENCH_TEST(renderer_cluster_page_gpu) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings();
    settings.clusterLodErrorPixels = 1.f;
    settings.gpuClusterLod = settings.gpuDrivenClusters = settings.clusterCulling = true;
    settings.clusterLodHiZ = true;
    settings.clusterWorkspaceBytes = 4u << 20;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "create renderer");
    auto target = makeTarget(device);
    REQUIRE(target, "create target");
    Scene scene(device);
    JobSystem jobs({.workerThreads = 0});
    MeshStream stream(scene, jobs, {.maxPending = 1});
    auto data = boxMesh(glm::vec3(.5f));
    auto mesh = scene.addMesh(data.desc());
    REQUIRE(mesh, "box mesh");
    auto mat = scene.addMaterial({});
    const auto recipe = [&] { return std::vector<MeshStream::Part>{{data}}; };
    auto low = stream.add(recipe), high = stream.add(recipe);
    auto bind = [&](MeshStream::Id id, float error) {
        auto inst = scene.addInstance({.mesh = *mesh, .material = mat});
        stream.bindCluster(inst, {.radius = .5f, .error = error}, false, id);
        return inst;
    };
    const auto a = bind(low, .15f), b = bind(high, .01f), c = bind(high, .4f);
    const auto view = lookAt({0, 0, 5}, {0, 0, 0});
    const auto frame = [&] {
        renderOnce(device, *renderer, scene, view, *target);
        CHECK(renderer->stats().clusterWorkspaceBytes <= settings.clusterWorkspaceBytes, "includes feedback buffers");
    };
    frame();
    frame();
    if (device.caps().indexedCommandLists) {
        const auto& st = renderer->stats();
        CHECK(st.clusterPagesGpu && st.clusterPagesRead && st.clusterPagesHiZ, "GPU demand read from frame fence");
        CHECK(st.clusterPageRequests == 2 && st.clusterPageFeedbackBytes > 0, "two distinct requests");
    }
    CHECK(stream.clusterWanted(a) && !stream.clusterWanted(b) && stream.clusterWanted(c), "placement bits");
    stream.update();
    jobs.waitAll();
    stream.update();
    CHECK(stream.stats().wanted == 2 && !stream.meshes(high).empty() && stream.meshes(low).empty(),
          "maximum priority per page");
    jobs.waitAll();
    REQUIRE(!stream.meshes(high).empty(), "loaded");
    CHECK(stream.setClusterMesh(c, stream.meshes(high).front(), true), "stable replacement");
    CHECK(scene.meshUsers(stream.meshes(high).front()) == 1, "pin detail");
    if (device.caps().indexedCommandLists) {
        settings.clusterLodTemporalHiZ = true;
        renderer->setSettings(settings);
        auto wall =
            scene.addInstance({.mesh = *mesh,
                               .material = mat,
                               .transform = glm::scale(glm::translate(glm::mat4(1), {0, 0, 3}), glm::vec3(12, 12, 1))});
        frame();
        frame();
        CHECK(renderer->stats().clusterPagesHidden == 2 && !stream.clusterWanted(c), "opaque wall hides both requests");
        scene.removeInstance(wall);
        frame();
        frame();
        CHECK(stream.clusterWanted(c), "newly visible after removing blocker");
        scene.setVisible(c, false);
        frame();
        CHECK(!stream.clusterWanted(c), "discard outstanding selection after hide");
        scene.setVisible(c, true);
    }
    CHECK(stream.setClusterMesh(c, *mesh, false), "release detail");
    frame();
    scene.removeInstance(a);
    auto replacement = bind(stream.add(recipe), .001f);
    frame();
    if (device.caps().indexedCommandLists) {
        CHECK(renderer->stats().clusterPagesRead && stream.clusterWanted(c),
              "reuse a completed result across compaction");
        CHECK(!stream.clusterWanted(replacement), "never assign the previous owner's bit to a reused slot");
    }
    scene.removeInstance(replacement);
    frame();
    frame();
    CHECK(stream.clusterWanted(c) && !stream.clusterWanted(b), "compaction preserves request ownership");
    if (device.caps().indexedCommandLists) {
        settings.clusterWorkspaceBytes = 256;
        renderer->setSettings(settings);
        frame();
        frame();
        const auto& st = renderer->stats();
        CHECK(!st.clusterLodCommands && st.clusterPagesGpu && st.clusterPagesRead && stream.clusterWanted(c),
              "page requests survive draw budget fallback");
        CHECK(st.clusterWorkspaceBytes <= 256, "page-only workspace stays bounded");
    }
    settings.clusterWorkspaceBytes = 64;
    renderer->setSettings(settings);
    frame();
    CHECK(!renderer->stats().clusterPagesGpu && stream.clusterWanted(c), "bounded CPU fallback");
}

QUENCH_TEST(renderer_cluster_lod) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings();
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    MeshData grid;
    constexpr unsigned n = 60;
    for (unsigned y = 0; y <= n; ++y)
        for (unsigned x = 0; x <= n; ++x) {
            grid.vertices.push_back({{float(x) / 30.f - 1.f, float(y) / 30.f - 1.f, 0}, {0, 0, 1}});
            if (x && y) {
                unsigned i = y * (n + 1) + x;
                grid.indices.insert(grid.indices.end(), {i - n - 2, i - n - 1, i, i - n - 2, i, i - 1});
            }
        }
    auto desc = grid.desc();
    desc.clusterLod = true;
    auto mesh = scene.addMesh(desc);
    REQUIRE(mesh, "%s", mesh.error().c_str());
    auto mat = scene.addMaterial({.emissive = {5, 0, 0}});
    scene.addInstance({.mesh = *mesh, .material = mat});
    const auto view = lookAt({0, 0, 5}, {0, 0, 0});
    auto frame = [&](float tolerance) {
        settings.clusterLodErrorPixels = tolerance;
        renderer->setSettings(settings);
        return renderOnce(device, *renderer, scene, view, *target);
    };
    const auto original = frame(0);
    CHECK(!renderer->stats().clusterLodInput && at(original, {32, 32}).r > 100, "full detail default");
    frame(.00001f);
    const auto fine = renderer->stats();
    CHECK(fine.clusterLodDrawn == n * n * 2 && fine.clusterLodDraws == 1 && !fine.clusterLodProxies,
          "contiguous leaves");
    auto pixels = frame(1);
    const auto coarse = renderer->stats();
    CHECK(coarse.clusterLodInput == fine.clusterLodDrawn && coarse.clusterLodDrawn > 0 &&
              coarse.clusterLodDrawn < coarse.clusterLodInput && coarse.clusterLodProxies == 1,
          "root replaces grid");
    CHECK(!std::memcmp(original.data(), pixels.data(), kSize * kSize * sizeof(Rgba8)),
          "planar silhouette and coverage");
    scene.addInstance({.mesh = *mesh, .material = mat, .transform = glm::scale(glm::mat4(1), {5, 1, 1})});
    settings.clusterCulling = true;
    frame(1);
    const auto mixed = renderer->stats();
    CHECK(mixed.clusterLodInput == 2 * coarse.clusterLodInput && mixed.clusterLodProxies > 1 &&
              mixed.clusterLodDrawn > 2 * coarse.clusterLodDrawn &&
              mixed.clusterLodDrawn + mixed.clusterLodCulled <= mixed.clusterLodInput,
          "scaled instances choose independent cuts");
    const auto reference = frame(1);
    settings.gpuClusterLod = true;
    const auto compact = frame(1);
    if (device.caps().computeShaders && device.caps().indirectDraw) {
        const auto gpu = renderer->stats();
        CHECK(gpu.clusterLodGpuDraws == 2 && gpu.clusterLodDraws == 2 &&
                  gpu.clusterLodGpuInput == mixed.clusterLodInput && !gpu.clusterLodInput,
              "one indirect draw per instance without CPU selection");
    }
    CHECK(!std::memcmp(reference.data(), compact.data(), kSize * kSize * sizeof(Rgba8)),
          "GPU selection matches CPU coverage");
    settings.clusterLodAudit = true;
    frame(1);
    CHECK(renderer->stats().clusterLodDrawn == mixed.clusterLodDrawn, "audit estimates the same cut");
    settings.clusterLodAudit = settings.gpuClusterLod = false;
    frame(0);
    CHECK(!renderer->stats().clusterLodDrawn && !renderer->stats().clusterLodProxies,
          "disable restores ordinary batching");

    // Opaque copies with identical cuts share both the compact indices and the
    // indirect command. A second mesh uses a different offset in the same dispatch.
    Scene copies(device);
    const auto firstMesh = copies.addMesh(desc);
    const auto secondMesh = copies.addMesh(desc);
    REQUIRE(firstMesh && secondMesh, "copy meshes");
    const auto red = copies.addMaterial({.emissive = {5, 0, 0}});
    for (float x : {-.9f, -.3f, .3f, .9f}) {
        const auto model = glm::scale(glm::translate(glm::mat4(1), {x, 0, 0}), glm::vec3(.23f));
        copies.addInstance({.mesh = x < 0 ? *firstMesh : *secondMesh, .material = red, .transform = model});
    }
    settings.clusterLodErrorPixels = 2;
    settings.clusterLodAudit = false;
    settings.gpuClusterLod = false;
    renderer->setSettings(settings);
    const auto cpuCopies = renderOnce(device, *renderer, copies, view, *target);
    CHECK(renderer->stats().clusterLodShared == 2 && renderer->stats().clusterLodDraws == 2,
          "matching ranges retain instancing");
    settings.gpuClusterLod = true;
    renderer->setSettings(settings);
    const auto gpuCopies = renderOnce(device, *renderer, copies, view, *target);
    CHECK(!std::memcmp(cpuCopies.data(), gpuCopies.data(), kSize * kSize * sizeof(Rgba8)), "instanced coverage");
    if (device.caps().computeShaders && device.caps().indirectDraw) {
        const auto batched = renderer->stats();
        CHECK(batched.clusterLodDispatches == 1 && batched.clusterLodGpuDraws == 2 &&
                  batched.clusterLodSharedInput == 4 * n * n * 2 &&
                  batched.clusterLodReservedBytes < 2 * grid.indices.size() * 4,
              "packed batches share a dispatch and reserve the selected spans");
        settings.clusterLodBudgetBytes = batched.clusterLodReservedBytes / 2;
        renderer->setSettings(settings);
        const auto split = renderOnce(device, *renderer, copies, view, *target);
        CHECK(renderer->stats().clusterLodGpuDraws == 1 && renderer->stats().clusterLodInput == 2 * n * n * 2 &&
                  renderer->stats().clusterLodReservedBytes <= settings.clusterLodBudgetBytes,
              "budget overflow uses CPU for the other run");
        CHECK(!std::memcmp(cpuCopies.data(), split.data(), kSize * kSize * sizeof(Rgba8)), "split coverage");
    }
    settings.clusterLodBudgetBytes = 0;

    if (device.caps().indexedCommandLists) {
        const auto saved = settings;
        settings.gpuDrivenClusters = true;
        settings.clusterCulling = true;
        settings.clusterLodHiZ = true;
        renderer->setSettings(settings);
        const auto native = renderOnce(device, *renderer, copies, view, *target);
        const auto st = renderer->stats();
        CHECK(st.clusterLodLists == 2 && st.clusterLodCommands == 4 && st.clusterLodDispatches == 8 &&
                  st.clusterDepthLevels > 1 && !st.clusterLodSharedInput,
              "native lists and scene depth");
        CHECK(!std::memcmp(cpuCopies.data(), native.data(), kSize * kSize * sizeof(Rgba8)), "native instance coverage");
        const auto openCount = renderer->downloadListTriangles();
        REQUIRE(openCount && *openCount > 0, "non-empty list");
        const auto wall = copies.addMesh(grid.desc());
        REQUIRE(wall, "ordinary non-LOD mesh");
        const auto wallMat = copies.addMaterial({.emissive = {0, 5, 0}});
        const auto blocker =
            copies.addInstance({.mesh = *wall,
                                .material = wallMat,
                                .transform = glm::scale(glm::translate(glm::mat4(1), {0, 0, 3}), glm::vec3(3))});
        const auto covered = renderOnce(device, *renderer, copies, view, *target);
        auto hiddenCount = renderer->downloadListTriangles();
        REQUIRE(hiddenCount, "read opaque commands");
        CHECK(*hiddenCount == 2 * n * n && at(covered, {32, 32}).g > 100, "wall alone remains, got %llu",
              static_cast<unsigned long long>(*hiddenCount));
        settings.clusterLodHiZ = false;
        renderer->setSettings(settings);
        const auto baseline = renderOnce(device, *renderer, copies, view, *target);
        auto allCount = renderer->downloadListTriangles();
        CHECK(allCount && *allCount == *openCount + 2 * n * n && !renderer->stats().clusterDepthLevels &&
                  !std::memcmp(covered.data(), baseline.data(), kSize * kSize * sizeof(Rgba8)),
              "Hi-Z saves hidden geometry");
        settings.clusterVisibilityBuffer = true;
        renderer->setSettings(settings);
        const auto filtered = renderOnce(device, *renderer, copies, view, *target);
        auto survivors = renderer->downloadListTriangles();
        CHECK(survivors && *survivors == 2 * n * n && renderer->stats().clusterVisibilityDraws &&
                  renderer->stats().clusterVisibilityBytes == kSize * kSize * 4 &&
                  !std::memcmp(filtered.data(), baseline.data(), kSize * kSize * sizeof(Rgba8)),
              "per-pixel instance IDs retain only the front opaque owner");
        settings.clusterVisibilityBuffer = false;
        renderer->setSettings(settings);
        // A partial occluder can expose the second instance of a merged
        // run. That draw must keep its nonzero base instance.
        copies.setTransform(blocker, glm::scale(glm::translate(glm::mat4(1), {-.8f, 0, 3}), glm::vec3(.8f, 2, 1)));
        auto partial = renderOnce(device, *renderer, copies, view, *target);
        settings.clusterVisibilityBuffer = true;
        renderer->setSettings(settings);
        auto owners = renderOnce(device, *renderer, copies, view, *target);
        CHECK(renderer->stats().clusterVisibilityBytes &&
                  !std::memcmp(owners.data(), partial.data(), kSize * kSize * sizeof(Rgba8)),
              "owners preserve non-leading visible instances");
        settings.clusterVisibilityBuffer = false;
        settings.clusterLodHiZ = true;
        renderer->setSettings(settings);
        auto split = renderOnce(device, *renderer, copies, view, *target);
        auto partialCount = renderer->downloadListTriangles();
        CHECK(partialCount && *partialCount < *openCount + 2 * n * n && *partialCount > 2 * n * n &&
                  !std::memcmp(partial.data(), split.data(), kSize * kSize * sizeof(Rgba8)),
              "split run keeps the exposed instance");
        copies.setTransform(blocker, glm::translate(glm::mat4(1), {10, 0, 3}));
        auto reopened = renderOnce(device, *renderer, copies, view, *target);
        CHECK(!std::memcmp(reopened.data(), native.data(), kSize * kSize * sizeof(Rgba8)),
              "no stale depth on disocclusion");
        settings.clusterLodTemporalHiZ = true;
        settings.clusterLodBudgetBytes = 1u << 20;
        renderer->setSettings(settings);
        copies.setTransform(blocker, glm::scale(glm::translate(glm::mat4(1), {0, 0, 3}), glm::vec3(3)));
        const auto warm = renderOnce(device, *renderer, copies, view, *target);
        const auto first = renderer->stats();
        CHECK(first.clusterDepthTemporal && !first.clusterDepthReused && first.clusterDepthLevels > 1 &&
                  !first.clusterDepthDraws && first.clusterLodDispatches == 4 &&
                  !std::memcmp(warm.data(), covered.data(), kSize * kSize * sizeof(Rgba8)),
              "temporal warmup");
        const auto cached = renderOnce(device, *renderer, copies, view, *target);
        const auto cachedCount = renderer->downloadListTriangles();
        CHECK(renderer->stats().clusterDepthReused && renderer->stats().clusterLodDispatches == 4 && cachedCount &&
                  *cachedCount == 2 * n * n && !std::memcmp(cached.data(), warm.data(), kSize * kSize * sizeof(Rgba8)),
              "previous depth leaves the wall alone");
        copies.setTransform(blocker, glm::translate(glm::mat4(1), {10, 0, 3}));
        auto visibleAgain = renderOnce(device, *renderer, copies, view, *target);
        CHECK(!std::memcmp(visibleAgain.data(), native.data(), kSize * kSize * sizeof(Rgba8)),
              "moving blocker invalidates old coverage");
        auto reset = view;
        reset.cut = true;
        renderOnce(device, *renderer, copies, reset, *target);
        CHECK(!renderer->stats().clusterDepthReused, "camera cut resets history");
        reset.cut = false;
        reset.fovY *= .9f;
        renderOnce(device, *renderer, copies, reset, *target);
        CHECK(!renderer->stats().clusterDepthReused, "projection change resets history");
        renderOnce(device, *renderer, copies, reset, *target);
        CHECK(renderer->stats().clusterDepthReused, "history resumes after reset");
        settings.clusterLodHiZ = false;
        renderer->setSettings(settings);
        renderOnce(device, *renderer, copies, reset, *target);
        settings.clusterLodHiZ = true;
        renderer->setSettings(settings);
        renderOnce(device, *renderer, copies, reset, *target);
        CHECK(!renderer->stats().clusterDepthReused, "disabled frame breaks history");
        reset.view = glm::translate(reset.view, glm::vec3(.02f, 0, 0));
        renderOnce(device, *renderer, copies, reset, *target);
        CHECK(renderer->stats().clusterDepthReused, "guarded reuse for small eye motion");
        reset.view = glm::translate(reset.view, glm::vec3(.2f, 0, 0));
        renderOnce(device, *renderer, copies, reset, *target);
        CHECK(renderer->stats().clusterDepthReused && renderer->stats().clusterLodDispatches == 12,
              "a longer step keeps the history and looks again");

        // Force two cuts under scratch pressure. The cached depth must never
        // change which LOD remains when a split run cannot fit.
        settings.clusterLodBudgetBytes = 256u << 10;
        renderer->setSettings(settings);
        copies.setTransform(blocker, glm::scale(glm::translate(glm::mat4(1), {0, 0, 3}), glm::vec3(3)), true);
        renderOnce(device, *renderer, copies, view, *target);
        const auto constrained = renderOnce(device, *renderer, copies, view, *target);
        CHECK(renderer->stats().clusterDepthReused && renderer->stats().clusterCutReused &&
                  renderer->stats().clusterLodDispatches == 4 && !renderer->stats().clusterGeometryUploadBytes &&
                  !renderer->stats().clusterDepthDraws &&
                  !std::memcmp(constrained.data(), warm.data(), kSize * kSize * sizeof(Rgba8)),
              "temporal budget fallback");
        copies.removeInstance(blocker);
        const auto removed = renderOnce(device, *renderer, copies, view, *target);
        CHECK(!std::memcmp(removed.data(), native.data(), kSize * kSize * sizeof(Rgba8)),
              "removed blocker exposes the scene immediately");
        settings.clusterLodAdaptiveHiZ = true;
        renderer->setSettings(settings);
        for (int i = 0; i < 5; ++i) renderOnce(device, *renderer, copies, view, *target);
        const auto paused = renderer->stats();
        CHECK(paused.clusterDepthBypassed && paused.clusterDepthSavings == 0 && paused.clusterCutReused &&
                  !paused.clusterLodDispatches && !paused.clusterDepthLevels && paused.clusterResidentBytes &&
                  !paused.clusterGeometryUploadBytes,
              "no hidden triangles: use cached list without depth");
        const auto restored = renderer->downloadListTriangles();
        CHECK(restored && *restored == *openCount, "restored list uses original packed slices");
        copies.removeMesh(*wall);
        const auto replaced = copies.addMesh(grid.desc());
        REQUIRE(replaced, "replacement geometry");
        copies.addInstance({.mesh = *replaced,
                            .material = wallMat,
                            .transform = glm::scale(glm::translate(glm::mat4(1), {0, 0, 3}), glm::vec3(3))});
        auto jump = view;
        jump.cut = true;
        const auto refreshed = renderOnce(device, *renderer, copies, jump, *target);
        CHECK(renderer->stats().clusterPageEvictions && !renderer->stats().clusterDepthBypassed &&
                  !renderer->stats().clusterCutReused && renderer->stats().clusterGeometryUploadBytes > 0 &&
                  renderer->stats().clusterGeometryUploadBytes < renderer->stats().clusterResidentBytes &&
                  !std::memcmp(refreshed.data(), warm.data(), kSize * kSize * sizeof(Rgba8)),
              "recycled mesh slot only uploads replacement");
        for (int i = 0; i < 5; ++i) renderOnce(device, *renderer, copies, view, *target);
        CHECK(renderer->stats().clusterDepthReused && renderer->stats().clusterDepthSavings > .04f &&
                  !renderer->stats().clusterDepthBypassed,
              "adaptive keeps a useful occluder");
        Scene different(device);
        const auto otherMesh = different.addMesh(desc);
        REQUIRE(otherMesh, "second scene");
        different.addInstance({.mesh = *otherMesh, .material = different.addMaterial({})});
        renderOnce(device, *renderer, different, view, *target);
        CHECK(renderer->stats().clusterDepthTemporal && !renderer->stats().clusterDepthReused,
              "scene change invalidates history");

        // An unchanged layout can retain individual slices as the eye moves.
        // Compare both the count and coverage to a fresh cut at each position.
        settings.clusterLodHiZ = false;
        settings.clusterLodErrorPixels = 1;
        settings.clusterLodBudgetBytes = 0;
        renderer->setSettings(settings);
        for (const float x : {.01f, .4f, 1.3f, -.2f}) {
            const auto shifted = lookAt({x, 0, 5}, {x, 0, 0});
            renderOnce(device, *renderer, scene, view, *target);
            const auto incremental = renderOnce(device, *renderer, scene, shifted, *target);
            const auto hot = renderer->downloadListTriangles();
            REQUIRE(hot, "incremental readback");
            CHECK(!renderer->stats().clusterGeometryUploadBytes && !renderer->stats().clusterCutReused &&
                      renderer->stats().clusterLodDispatches == 4,
                  "motion changes selection, not the resident arena");
            renderOnce(device, *renderer, different, view, *target);
            const auto fresh = renderOnce(device, *renderer, scene, shifted, *target);
            const auto cold = renderer->downloadListTriangles();
            CHECK(cold && *cold == *hot && renderer->stats().clusterGeometryUploadBytes &&
                      !std::memcmp(incremental.data(), fresh.data(), kSize * kSize * sizeof(Rgba8)),
                  "moving cut matches fresh arena");
        }
        settings.clusterWorkspaceBytes = 1;
        renderer->setSettings(settings);
        const auto lowMemoryPixels = renderOnce(device, *renderer, scene, view, *target);
        CHECK(renderer->stats().clusterMemoryLimited && !renderer->stats().clusterWorkspaceBytes &&
                  !renderer->stats().clusterLodCommands && at(lowMemoryPixels, {32, 32}).r > 100,
              "an impossible budget drops retained GPU buffers and draws the CPU cut");
        settings.clusterWorkspaceBytes = 8u << 20;
        renderer->setSettings(settings);
        renderOnce(device, *renderer, scene, view, *target);
        CHECK(renderer->stats().clusterLodCommands && renderer->stats().clusterWorkspaceBytes > 0 &&
                  renderer->stats().clusterWorkspaceBytes <= settings.clusterWorkspaceBytes,
              "raising the cap restores native lists");
        settings = saved;
    }

    // Virtual occluders isolate visibility from depth testing. Narrow panels side by side: none hides a cluster by
    // itself, all together hide those behind them. A strip at the left edge stays open, so that the grid as a whole is
    // never hidden.
    Scene panels(device);
    panels.setEnvironment(sunOnly());
    const auto panelMesh = panels.addMesh(desc);
    REQUIRE(panelMesh, "grid behind panels");
    panels.addInstance({.mesh = *panelMesh, .material = panels.addMaterial({.emissive = {5, 0, 0}})});
    settings.clusterCulling = settings.occlusionCulling = true;
    settings.clusterLodAudit = true;
    settings.clusterLodErrorPixels = .00001f;
    const auto row = [](float slit) {
        std::vector<Occluder> covers;
        for (float x = -.35f; x < .6f; x += .05f)
            if (std::abs(x) >= slit) covers.push_back({{x, 0, 2.4f}, {.05f, 0, 0}, {0, 2, 0}});
        return covers;
    };
    for (bool compute : {false, true}) {
        settings.gpuClusterLod = compute;
        panels.setOccluders(row(0));
        settings.clusterLodHiZ = false;
        renderer->setSettings(settings);
        auto visible = renderOnce(device, *renderer, panels, view, *target);
        CHECK(at(visible, {32, 32}).r > 100 && !renderer->stats().clusterLodHiZCulled,
              "single panels cannot hide the grid");
        settings.clusterLodHiZ = true;
        renderer->setSettings(settings);
        auto hidden = renderOnce(device, *renderer, panels, view, *target);
        const auto culled = unsigned(renderer->stats().clusterLodHiZCulled);
        CHECK(at(hidden, {32, 32}).r < 100 && at(hidden, {20, 32}).r > 100 && culled > n * n && culled < n * n * 2,
              "the depth hierarchy combines the panels, red %d, beside them %d, culled %u", int(at(hidden, {32, 32}).r),
              int(at(hidden, {20, 32}).r), culled);
        panels.setOccluders(row(.13f));
        auto open = renderOnce(device, *renderer, panels, view, *target);
        CHECK(at(open, {32, 32}).r > 100 && renderer->stats().clusterLodHiZCulled < culled,
              "uncovered cells preserve a slit");
        // Two walls that cover the picture hide the whole grid before its clusters are looked at.
        const Occluder covers[] = {{{-.95f, 0, 2.4f}, {1.22f, 0, 0}, {0, 2, 0}},
                                   {{.95f, 0, 2.4f}, {1.22f, 0, 0}, {0, 2, 0}}};
        panels.setOccluders(covers);
        renderOnce(device, *renderer, panels, view, *target);
        CHECK(renderer->stats().occluded == 1 && !renderer->stats().clusterLodHiZCulled,
              "the walls hide the grid together: %u", renderer->stats().occluded);
        panels.setOccluders({});
        auto clear = renderOnce(device, *renderer, panels, view, *target);
        CHECK(at(clear, {32, 32}).r > 100 && !renderer->stats().clusterLodCulled, "no stale depth");
    }
    settings.gpuClusterLod = settings.clusterLodAudit = settings.occlusionCulling = false;

    // Keep tolerance fixed while moving the camera. A curved mesh must refine and then
    // coarsen again without re-uploading either mesh or changing the source index count.
    Scene relief(device);
    for (auto& v : grid.vertices) v.position.z = .15f * std::sin(v.position.x * 12.f) * std::cos(v.position.y * 8.f);
    auto curved = relief.addMesh(desc);
    REQUIRE(curved, "%s", curved.error().c_str());
    relief.addInstance({.mesh = *curved, .material = relief.addMaterial({.emissive = {5, 0, 0}})});
    settings.clusterLodErrorPixels = .35f;
    settings.clusterCulling = false;
    renderer->setSettings(settings);
    const auto atDistance = [&](float d) {
        renderOnce(device, *renderer, relief, lookAt({0, 0, d}, {0, 0, 0}), *target);
        return renderer->stats().clusterLodDrawn;
    };
    const auto distant = atDistance(100.f);
    const auto close = atDistance(2.6f);
    CHECK(distant > 0 && distant < close && close <= n * n * 2 && atDistance(100.f) == distant,
          "distance changes the cut");
    const auto oblique = lookAt({1.8f, .45f, 2.4f}, {0, 0, 0});
    settings.clusterLodErrorPixels = 2.5f;
    renderer->setSettings(settings);
    const auto cpuPixels = renderOnce(device, *renderer, relief, oblique, *target);
    settings.gpuClusterLod = true;
    renderer->setSettings(settings);
    const auto gpuPixels = renderOnce(device, *renderer, relief, oblique, *target);
    CHECK(!std::memcmp(cpuPixels.data(), gpuPixels.data(), kSize * kSize * sizeof(Rgba8)),
          "oblique relief matches the CPU cut");
}

// Every page of a full pool can still be wanted. The one that is needed least must not keep out one needed far more.
QUENCH_TEST(renderer_cluster_page_pressure) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings();
    settings.clusterLodErrorPixels = 1.5f;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    JobSystem jobs({.workerThreads = 0});
    const auto data = boxMesh(glm::vec3(1));
    const auto bytes = data.vertices.size() * sizeof(Vertex) + data.indices.size() * sizeof(std::uint32_t);
    MeshStream stream(scene, jobs, {.residentBytes = bytes});
    const auto base = scene.addMesh(data.desc());
    REQUIRE(base, "base mesh");
    const auto material = scene.addMaterial({});
    struct Placement {
        MeshStream::Id page;
        InstanceId instance;
    };
    const auto place = [&](float x, float error) {
        const auto id = stream.add([&] { return std::vector<MeshStream::Part>{{data}}; });
        const auto instance = scene.addInstance(
            {.mesh = *base, .material = material, .transform = glm::translate(glm::mat4(1), {x, 0, 0})});
        stream.bindCluster(instance, {.radius = 1, .error = error}, false, id);
        return Placement{id, instance};
    };
    // One frame of a game that shows the detail of a page as long as it is wanted.
    const auto frames = [&](int count, std::span<const Placement> placements) {
        for (int i = 0; i < count; ++i) {
            renderOnce(device, *renderer, scene, lookAt({0, 0, 5}, {0, 0, 0}), *target);
            stream.update();
            CHECK(stream.stats().bytes <= bytes, "hard published page budget");
            for (const auto& p : placements) {
                const auto detail = stream.meshes(p.page);
                const bool show = !detail.empty() && stream.clusterWanted(p.instance);
                stream.setClusterMesh(p.instance, show ? detail.front() : *base, show);
            }
            jobs.waitAll();
        }
    };
    std::array placements{place(-1, .15f), Placement{}, Placement{}};
    frames(4, std::span(placements).first(1));
    REQUIRE(stream.meshes(placements[0].page).size() == 1, "the only page of the pool");
    placements[1] = place(0, .2f);
    frames(6, std::span(placements).first(2));
    CHECK(!stream.meshes(placements[0].page).empty() && !stream.stats().evictions,
          "a similar need does not swap pages");
    placements[2] = place(1, 1.5f);
    frames(6, placements);
    CHECK(stream.meshes(placements[2].page).size() == 1 && stream.meshes(placements[0].page).empty(),
          "the page with ten times the error on the screen gets the place");
    const auto uploads = stream.stats().uploads;
    frames(12, placements);
    CHECK(stream.stats().uploads == uploads && stream.meshes(placements[2].page).size() == 1, "and keeps it");
}

// Pages that yield must make enough room for the one that waits. Otherwise they would only go and come back.
QUENCH_TEST(renderer_cluster_page_no_room) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings();
    settings.clusterLodErrorPixels = 1.5f;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    JobSystem jobs({.workerThreads = 0});
    const auto data = boxMesh(glm::vec3(1));
    const auto bytes = data.vertices.size() * sizeof(Vertex) + data.indices.size() * sizeof(std::uint32_t);
    MeshStream stream(scene, jobs, {.residentBytes = 2 * bytes});
    const auto base = scene.addMesh(data.desc());
    REQUIRE(base, "base mesh");
    const auto material = scene.addMaterial({});
    struct Placement {
        MeshStream::Id page;
        InstanceId instance;
    };
    std::vector<Placement> placements;
    // The first two fit together. The third takes the whole pool, and only the first is needed much less.
    for (const auto& [parts, error] : {std::pair{1u, .15f}, {1u, 1.5f}, {2u, 2.f}}) {
        const auto id = stream.add([&data, parts] { return std::vector<MeshStream::Part>(parts, {data}); });
        const auto instance = scene.addInstance({.mesh = *base, .material = material});
        stream.bindCluster(instance, {.radius = 1, .error = error}, false, id);
        placements.push_back({id, instance});
        for (int i = 0; i < 8; ++i) {
            renderOnce(device, *renderer, scene, lookAt({0, 0, 5}, {0, 0, 0}), *target);
            stream.update();
            for (const auto& p : placements) {
                const auto detail = stream.meshes(p.page);
                const bool show = !detail.empty() && stream.clusterWanted(p.instance);
                stream.setClusterMesh(p.instance, show ? detail.front() : *base, show);
            }
            jobs.waitAll();
        }
    }
    CHECK(stream.stats().deferred == 1 && !stream.stats().evictions && stream.stats().uploads == 2,
          "%u deferred, %u evictions, %u uploads", stream.stats().deferred, stream.stats().evictions,
          stream.stats().uploads);
}

// The size of a mesh must not take it off the GPU: above 512 leaves of 512 triangles the leaves grow instead.
QUENCH_TEST(renderer_cluster_large_mesh) {
    QUENCH_GPU_DEVICE(device);
    if (!device.caps().computeShaders || !device.caps().indirectDraw) QUENCH_SKIP("no GPU selection on this device");
    auto settings = plainSettings();
    settings.gpuClusterLod = true;
    settings.clusterLodHiZ = false;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    MeshData grid;
    constexpr std::uint32_t n = 370, triangles = n * n * 2;
    for (std::uint32_t y = 0; y <= n; ++y)
        for (std::uint32_t x = 0; x <= n; ++x) {
            grid.vertices.push_back({{float(x) * 2 / n - 1, float(y) * 2 / n - 1, 0}, {0, 0, 1}});
            const auto i = y * (n + 1) + x;
            if (x && y) grid.indices.insert(grid.indices.end(), {i - n - 2, i - n - 1, i, i - n - 2, i, i - 1});
        }
    auto desc = grid.desc();
    desc.clusterLod = true;
    const auto mesh = scene.addMesh(desc);
    REQUIRE(mesh, "%s", mesh.error().c_str());
    scene.addInstance({.mesh = *mesh, .material = scene.addMaterial({.emissive = {5, 0, 0}})});
    const auto view = lookAt({0, 0, 5}, {0, 0, 0});
    const auto full = renderOnce(device, *renderer, scene, view, *target);
    settings.clusterLodErrorPixels = 1;
    for (const bool native : {false, true}) {
        if (native && !device.caps().indexedCommandLists) continue;
        settings.gpuDrivenClusters = native;
        renderer->setSettings(settings);
        const auto pixels = renderOnce(device, *renderer, scene, view, *target);
        const auto& st = renderer->stats();
        CHECK(st.clusterLodGpuDraws == 1 && st.clusterLodGpuInput == triangles, "%s: %u draws selected on the GPU",
              native ? "lists" : "portable", st.clusterLodGpuDraws);
        CHECK(!std::memcmp(full.data(), pixels.data(), kSize * kSize * sizeof(Rgba8)), "coverage");
        if (!native) continue;
        const auto listed = renderer->downloadListTriangles();
        CHECK(listed && *listed < triangles / 8, "%llu of %u triangles in the list",
              static_cast<unsigned long long>(listed ? *listed : 0), triangles);
    }
}

// Two blockers can share the pixels of the last frame and still leave a gap after one small step: the near edge
// moves further across the image than the far one. What shows in the gap has to be there in the same frame.
QUENCH_TEST(renderer_cluster_history_gap) {
    QUENCH_GPU_DEVICE(device);
    if (!device.caps().indexedCommandLists) QUENCH_SKIP("no indexed command lists on this device");
    auto settings = plainSettings();
    settings.clusterLodErrorPixels = 1;
    settings.gpuClusterLod = settings.gpuDrivenClusters = settings.clusterCulling = true;
    settings.clusterLodHiZ = settings.clusterLodTemporalHiZ = true;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const auto box = addMesh(scene, boxMesh(glm::vec3(.5f)));
    const auto place = [&](glm::vec3 center, glm::vec3 size, glm::vec3 glow) {
        const auto material = scene.addMaterial({.baseColor = glm::vec4(0, 0, 0, 1), .emissive = glow});
        scene.addInstance(
            {.mesh = box, .material = material, .transform = glm::scale(glm::translate(glm::mat4(1), center), size)});
    };
    place({-4, 0, -1.21f}, {8, 8, .02f}, {0, 5, 0});   // everything left of x = 0, 1.2 m away
    place({4.99f, 0, -6}, {10, 12, .1f}, {0, 0, 5});   // everything right of x = -0.01, 6 m away
    place({-.46f, 0, -12}, glm::vec3(.6f), {5, 0, 0}); // behind both
    const auto frame = [&](float x) {
        return renderOnce(device, *renderer, scene, lookAt({x, 0, 0}, {x, 0, -1}), *target);
    };
    const auto red = [](const std::vector<Rgba8>& pixels) {
        return std::ranges::count_if(pixels, [](Rgba8 c) { return c.r > 100 && c.g < 50 && c.b < 50; });
    };
    frame(0);
    CHECK(!red(frame(0)) && renderer->stats().clusterDepthReused, "the walls hide the box");
    const auto stepped = frame(.09f);
    CHECK(renderer->stats().clusterDepthReused, "a small step keeps the last depth");
    settings.clusterLodHiZ = false;
    renderer->setSettings(settings);
    const auto reference = frame(.09f);
    CHECK(red(reference) > 5, "the step opens a gap, %d pixels", int(red(reference)));
    CHECK(!std::memcmp(stepped.data(), reference.data(), kSize * kSize * sizeof(Rgba8)),
          "the box is there in the frame that uncovers it, %d of %d pixels", int(red(stepped)), int(red(reference)));
}

// The same for a crowd: whatever moved, the eye or a blocker, a frame that starts from old depth shows what a frame
// without any depth test shows.
QUENCH_TEST(renderer_cluster_history_motion) {
    QUENCH_GPU_DEVICE(device);
    if (!device.caps().indexedCommandLists) QUENCH_SKIP("no indexed command lists on this device");
    auto settings = plainSettings();
    settings.clusterLodErrorPixels = 1;
    settings.gpuClusterLod = settings.gpuDrivenClusters = settings.clusterCulling = true;
    settings.clusterLodHiZ = false;
    auto open = Renderer::create(device, settings);
    settings.clusterLodHiZ = settings.clusterLodTemporalHiZ = true;
    auto temporal = Renderer::create(device, settings);
    REQUIRE(open && temporal, "renderers");
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    // A ball with a tree of clusters, a box without one.
    const auto ball = sphereMesh(1.f, 96, 64);
    auto desc = ball.desc();
    desc.clusterLod = true;
    const auto tree = scene.addMesh(desc);
    REQUIRE(tree, "%s", tree.error().c_str());
    const auto box = addMesh(scene, boxMesh(glm::vec3(1)));
    std::uint32_t state = 7;
    const auto random = [&](float a, float b) {
        state = state * 1664525u + 1013904223u;
        return a + (b - a) * float(state >> 8) / float(1u << 24);
    };
    std::vector<InstanceId> crowd;
    std::vector<glm::mat4> at;
    for (int i = 0; i < 120; ++i) {
        MaterialDesc m{.baseColor = glm::vec4(0, 0, 0, 1)};
        m.emissive = {random(.1f, 3), random(.1f, 3), random(.1f, 3)};
        const bool wall = i < 24;
        if (i % 7 == 3) m.alphaCutoff = .5f; // drawn after the depth is kept
        auto pose =
            glm::translate(glm::mat4(1), {random(-9, 9), random(-5, 5), wall ? random(-9, -3) : random(-40, -8)});
        pose = glm::rotate(pose, random(-.6f, .6f), glm::normalize(glm::vec3(random(-1, 1), 1, random(-1, 1))));
        pose = glm::scale(pose, wall ? glm::vec3(random(1, 3), random(1, 3), .1f) : glm::vec3(random(.1f, .8f)));
        at.push_back(pose);
        crowd.push_back(scene.addInstance(
            {.mesh = !wall && i % 3 ? *tree : box, .material = scene.addMaterial(m), .transform = pose}));
    }
    glm::vec3 eye(0);
    std::uint64_t less = 0, more = 0;
    int again = 0, reused = 0;
    for (int f = 0; f < 60; ++f) {
        // Still, creeping, at a run, at the speed of a plane.
        const float step = std::array{0.f, .03f, .3f, 2.f}[std::size_t(f / 15)];
        eye += step * glm::vec3(std::cos(float(f) * .7f), .4f * std::sin(float(f) * 1.3f), 0);
        if (f % 2)
            for (int i = f % 5; i < 24; i += 5)
                scene.setTransform(crowd[std::size_t(i)],
                                   glm::translate(glm::mat4(1), {random(-1, 1), random(-1, 1), 0}) *
                                       at[std::size_t(i)]);
        const auto view = lookAt(eye, eye + glm::vec3(.05f * std::sin(float(f)), 0, -1));
        const auto reference = renderOnce(device, *open, scene, view, *target);
        const auto all = open->downloadListTriangles();
        const auto pixels = renderOnce(device, *temporal, scene, view, *target);
        const auto listed = temporal->downloadListTriangles();
        REQUIRE(all && listed, "readback");
        reused += temporal->stats().clusterDepthReused;
        again += temporal->stats().clusterLodDispatches > 8;
        more += *all;
        less += *listed;
        int wrong = 0;
        for (std::size_t i = 0; i < pixels.size(); ++i)
            wrong += std::memcmp(&pixels[i], &reference[i], sizeof(Rgba8)) != 0;
        CHECK(!wrong, "frame %d: %d pixels differ", f, wrong);
    }
    CHECK(reused >= 30 && again >= 15, "%d frames reuse depth, %d look twice", reused, again);
    CHECK(less < more * 3 / 4, "%llu of %llu triangles", static_cast<unsigned long long>(less),
          static_cast<unsigned long long>(more));
}

// A fifth of the triangles behind a wall pays for the old depth while the eye rests, not for the second look on the
// way.
QUENCH_TEST(renderer_cluster_adaptive_motion) {
    QUENCH_GPU_DEVICE(device);
    if (!device.caps().indexedCommandLists) QUENCH_SKIP("no indexed command lists on this device");
    auto settings = plainSettings();
    settings.clusterLodErrorPixels = 1;
    settings.gpuClusterLod = settings.gpuDrivenClusters = settings.clusterCulling = true;
    settings.clusterLodHiZ = settings.clusterLodTemporalHiZ = settings.clusterLodAdaptiveHiZ = true;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const auto ball = sphereMesh(.5f, 96, 64);
    auto desc = ball.desc();
    desc.clusterLod = true;
    const auto tree = scene.addMesh(desc);
    REQUIRE(tree, "%s", tree.error().c_str());
    const auto stone = scene.addMaterial({});
    const auto put = [&](MeshId mesh, glm::vec3 center, glm::vec3 size) {
        scene.addInstance(
            {.mesh = mesh, .material = stone, .transform = glm::scale(glm::translate(glm::mat4(1), center), size)});
    };
    for (const float x : {-5.4f, -4.2f, -1.f, -.1f, .8f, 1.7f, 2.6f, 3.5f, 4.4f, 5.3f})
        put(*tree, {x, 0, -12}, glm::vec3(1));
    put(addMesh(scene, boxMesh(glm::vec3(.5f))), {-2.65f, 0, -6}, {2.7f, 3, .1f}); // in front of the first two
    const auto frame = [&](float x) {
        renderOnce(device, *renderer, scene, lookAt({x, 0, 0}, {x, 0, -1}), *target);
        return renderer->stats();
    };
    for (int i = 0; i < 8; ++i) frame(0);
    const auto still = frame(0);
    CHECK(still.clusterDepthSavings > .06f && still.clusterDepthSavings < .5f, "%.2f hidden",
          still.clusterDepthSavings);
    CHECK(!still.clusterDepthBypassed && still.clusterDepthReused, "a still eye uses the old depth");
    for (int i = 1; i < 6; ++i) {
        const auto moving = frame(.01f * float(i));
        CHECK(moving.clusterDepthBypassed && moving.clusterLodDispatches <= 4, "step %d: %u dispatches", i,
              moving.clusterLodDispatches);
    }
    const float stop = .01f * 5.f; // exactly the last step: any other position is a motion
    CHECK(!frame(stop).clusterDepthBypassed, "the depth test is back at the stop");
    CHECK(frame(stop).clusterDepthReused, "and has the old depth one frame later");
}

QUENCH_TEST(renderer_cluster_index_ranges) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings();
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    MeshData data;
    for (float x : {-1.f, 30.f, 1.f}) {
        auto box = boxMesh(glm::vec3(0.25f));
        for (auto i : box.indices) data.indices.push_back(i + std::uint32_t(data.vertices.size()));
        for (auto v : box.vertices) {
            v.position.x += x;
            data.vertices.push_back(v);
        }
    }
    auto desc = data.desc();
    desc.clusterTriangles = 12;
    auto made = scene.addMesh(desc);
    REQUIRE(made, "%s", made.error().c_str());
    scene.addInstance({.mesh = *made, .material = scene.addMaterial({})});
    auto view = lookAt({0, 0, 5}, {0, 0, 0});
    auto original = renderOnce(device, *renderer, scene, view, *target);
    settings.clusterCulling = true;
    renderer->setSettings(settings);
    auto pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().clusterTrianglesCulled == 12, "only the middle group");
    CHECK(!std::memcmp(original.data(), pixels.data(), kSize * kSize * sizeof(Rgba8)), "unchanged visible ranges");
    settings.gpuClusterCulling = true;
    renderer->setSettings(settings);
    pixels = renderOnce(device, *renderer, scene, view, *target);
    if (device.caps().computeShaders && device.caps().indirectDraw)
        CHECK(renderer->stats().gpuClusters == 3, "GPU cluster arguments");
    CHECK(!std::memcmp(original.data(), pixels.data(), kSize * kSize * sizeof(Rgba8)), "identical indirect draws");
}

QUENCH_TEST(renderer_shadow_darkens_the_ground) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.shadowCascades = 2;
    settings.shadowMapSize = 512;
    settings.shadowDistance = 30.0f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().shadowCascades == 0) QUENCH_SKIP("no shadow maps on this device");
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance({.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {0, 1.5f, 0})});
    addSun(scene, glm::normalize(glm::vec3(1.0f, -1.0f, 0.0f))); // the box's shadow falls 1.5 m toward +x
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 9.0f, 0), glm::vec3(0), glm::vec3(0, 0, -1));
    std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, view, *target);
    const glm::ivec2 shadowPixel = pixelOf(view, glm::vec3(1.5f, 0, 0)), litPixel = pixelOf(view, glm::vec3(-3, 0, 0));
    const int shadowed = sum(at(pixels, shadowPixel)), lit = sum(at(pixels, litPixel));
    CHECK(shadowed * 10 < lit * 7, "the shadow is darker: %d vs %d (pixels %d,%d and %d,%d)", shadowed, lit,
          shadowPixel.x, shadowPixel.y, litPixel.x, litPixel.y);
    CHECK(renderer->stats().shadowInstances >= 2 && renderer->stats().shadowDraws >= 2, "shadow draws %u",
          renderer->stats().shadowDraws);

    settings.shadowCascades = 0;
    renderer->setSettings(settings);
    pixels = renderOnce(device, *renderer, scene, view, *target);
    const int noShadow = sum(at(pixels, shadowPixel));
    CHECK(std::abs(noShadow - sum(at(pixels, litPixel))) < 12, "without shadows both are lit: %d vs %d", noShadow,
          sum(at(pixels, litPixel)));
}

// An instance that casts no shadows (Scene::setCastsShadows): a shell 5 cm around a box, as an inverted-hull outline
// is, shadows neither the box inside it nor the ground, with shadow maps and with traced shadows.
QUENCH_TEST(renderer_instance_without_shadows) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.shadowCascades = 2;
    settings.shadowMapSize = 2048;
    settings.shadowDistance = 30.0f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().shadowCascades == 0) QUENCH_SKIP("no shadow maps on this device");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(1.0f)));
    const MeshId shellMesh = addMesh(scene, boxMesh(glm::vec3(1.05f)));
    const MeshId roofMesh = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
    // The shell's faces toward the camera are culled, as an outline's are: the camera sees the box through it.
    const MaterialId inside = scene.addMaterial({.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance({.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {0, 1.0f, 0})});
    const glm::mat4 flipped = glm::translate(glm::mat4(1.0f), {0, 1.0f, 0}) * glm::scale(glm::mat4(1.0f), {-1, 1, 1});
    const InstanceId shell = scene.addInstance({.mesh = shellMesh, .material = inside, .transform = flipped});
    // A box in the air whose shadow falls on open ground at x -3.
    const InstanceId roof = scene.addInstance(
        {.mesh = roofMesh, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {-6.0f, 3.0f, 0})});
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const glm::ivec2 top = pixelOf(kTopView, {0.0f, 2.0f, 0.0f}), under = pixelOf(kTopView, {-3.0f, 0, 0}),
                     open = pixelOf(kTopView, {-3.0f, 0, 3.0f});
    const auto check = [&](const char* how) {
        scene.setCastsShadows(shell, true);
        scene.setCastsShadows(roof, true);
        std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, kTopView, *target);
        REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
        const float lit = sceneValue(at(pixels, open)).g;
        const float shelled = sceneValue(at(pixels, top)).g / lit, roofed = sceneValue(at(pixels, under)).g / lit;
        scene.setCastsShadows(shell, false);
        scene.setCastsShadows(roof, false);
        pixels = renderOnce(device, *renderer, scene, kTopView, *target);
        REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
        const float litAfter = sceneValue(at(pixels, open)).g;
        const float free = sceneValue(at(pixels, top)).g / litAfter, clear = sceneValue(at(pixels, under)).g / litAfter;
        std::printf("  %s: the box's top %.3f of open ground inside a shell that casts, %.3f inside one that does "
                    "not; the ground under the box in the air %.3f, %.3f\n",
                    how, double(shelled), double(free), double(roofed), double(clear));
        CHECK(shelled < 0.2f && roofed < 0.2f, "%s: casters shadow: %.3f, %.3f", how, double(shelled), double(roofed));
        CHECK(free > 0.9f && std::abs(clear - 1.0f) < 0.05f, "%s: no shadows from instances that cast none: %.3f, %.3f",
              how, double(free), double(clear));
    };
    check("shadow maps");
    settings.sunShadows = SunShadows::RayTraced;
    settings.shadowRays = 1;
    settings.shadowSoftness = 0.0f;
    renderer->setSettings(settings);
    if (renderer->effects().sunShadows == SunShadows::RayTraced) check("traced shadows");
}

QUENCH_TEST(renderer_cutout_shadows_let_light_through_the_holes) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, shadowSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().shadowCascades == 0) QUENCH_SKIP("no shadow maps on this device");
    Result<SurfaceId> custom =
        renderer->addSurface({.vertexShader = shaders::render_test.find("surface_vs"),
                              .fragmentShader = shaders::render_test.find("surface_fs"),
                              .shadowFragmentShader = shaders::render_test.find("surface_shadow_fs"),
                              .name = "flat"});
    Result<SurfaceId> customWithout = renderer->addSurface({.vertexShader = shaders::render_test.find("surface_vs"),
                                                            .fragmentShader = shaders::render_test.find("surface_fs"),
                                                            .name = "flat without shadow entries"});
    REQUIRE(custom && customWithout, "custom surfaces");
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId panel = addMesh(scene, planeMesh(glm::vec2(1.0f)));
    const std::vector<std::byte> cut = halfCutPixels();
    Result<TextureId> texture = scene.addTexture({.width = 16, .height = 16, .pixels = cut, .mipmaps = false});
    REQUIRE(texture, "%s", texture.error().c_str());
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(0.5f), .roughness = 0.9f})});
    MaterialDesc fence{.alphaCutoff = 0.5f};
    fence.textures[0] = *texture;
    const MaterialId fenceMaterial = scene.addMaterial(fence);
    const InstanceId caster = scene.addInstance({.mesh = panel, .material = fenceMaterial, .transform = kPanelPlace});
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // The holes (u < 0.5, x < 0 on the panel) shadow the ground at x 1..2, the solid half at x 2..3.
    const glm::ivec2 hole = pixelOf(kTopView, {1.5f, 0, 0.3f}), solid = pixelOf(kTopView, {2.5f, 0, 0.3f}),
                     lit = pixelOf(kTopView, {-3.0f, 0, 0.3f});
    const auto measure = [&](const char* what, bool holes) {
        const std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, kTopView, *target);
        REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
        const int h = sum(at(pixels, hole)), s = sum(at(pixels, solid)), l = sum(at(pixels, lit));
        CHECK(s * 10 < l * 7, "%s: the solid part shadows: %d vs lit %d", what, s, l);
        if (holes)
            CHECK(std::abs(h - l) * 20 < l, "%s: light passes through the holes: %d vs lit %d", what, h, l);
        else
            CHECK(h * 10 < l * 7, "%s: no holes, the shadow is solid: %d vs lit %d", what, h, l);
    };
    measure("alpha cutoff 0.5", true);
    CHECK(renderer->stats().shadowDraws >= 2, "shadow draws %u", renderer->stats().shadowDraws);
    fence.alphaCutoff = 0.0f;
    scene.setMaterial(fenceMaterial, fence);
    measure("no cutoff", false);

    // A surface's own opacity (the test surface: 0 where u < 0.5) cuts its shadow through its surface_shadow_fs;
    // without it the standard surface's opacity (1 here) is used.
    MaterialDesc own{.surface = *custom, .alphaCutoff = 0.5f};
    own.params[1] = glm::vec4(1.0f);
    scene.setInstanceMaterial(caster, scene.addMaterial(own));
    measure("surface opacity", true);
    own.surface = *customWithout;
    scene.setInstanceMaterial(caster, scene.addMaterial(own));
    measure("surface without shadow entries", false);
}

// A flat ground under a sun 45 degrees up, seen from above: a normal map that tilts the normal toward the sun
// (along the tangent, +u, or the bitangent, -v) brightens it by about 1 / cos 45, a tilt away darkens it; an
// emissive map multiplies the material's emissive.
QUENCH_TEST(renderer_normal_and_emissive_maps) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.sky = false;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const auto flatTexture = [&](std::array<std::uint8_t, 3> rgb, bool srgb) {
        std::vector<std::byte> pixels(4 * 4 * 4, std::byte{255});
        for (std::size_t i = 0; i < 16; ++i)
            for (std::size_t c = 0; c < 3; ++c) pixels[i * 4 + c] = std::byte{rgb[c]};
        Result<TextureId> texture = scene.addTexture({.width = 4, .height = 4, .pixels = pixels, .srgb = srgb});
        CHECK(texture, "texture: %s", texture ? "" : texture.error().c_str());
        return texture ? *texture : TextureId{};
    };
    // Tangent-space normals (x along +u, y toward -v) as texels: 0.5 + 0.5 * n.
    const TextureId towardMinusU = flatTexture({37, 128, 218}, false);
    const TextureId towardPlusU = flatTexture({218, 128, 218}, false);
    const TextureId towardMinusV = flatTexture({128, 218, 218}, false);
    MaterialDesc desc{.baseColor = glm::vec4(0.5f), .roughness = 0.9f};
    const MaterialId material = scene.addMaterial(desc);
    scene.addInstance({.mesh = ground, .material = material});
    const LightId sun = addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const glm::ivec2 center = pixelOf(kTopView, glm::vec3(0.0f));
    const auto measure = [&](TextureId normals) {
        desc.textures[2] = normals;
        scene.setMaterial(material, desc);
        return sceneValue(at(renderOnce(device, *renderer, scene, kTopView, *target), center)).g;
    };
    // The plane's u runs along +x and its v along +z; the sun travels toward +x (it comes from -x).
    const float flat = measure({});
    const float toward = measure(towardMinusU), away = measure(towardPlusU);
    CHECK(toward > flat * 1.25f && away < flat * 0.3f, "tangent: flat %f, toward the sun %f, away %f", double(flat),
          double(toward), double(away));
    // A sun from -z: the bitangent (toward -v, -z) faces it.
    scene.setLight(sun, {.type = LightType::Directional,
                         .color = glm::vec3(5.0f),
                         .direction = glm::normalize(glm::vec3(0.0f, -1.0f, 1.0f))});
    const float flatZ = measure({}), towardZ = measure(towardMinusV);
    CHECK(towardZ > flatZ * 1.25f, "bitangent: flat %f, toward the sun %f", double(flatZ), double(towardZ));

    scene.removeLight(sun);
    desc.textures[2] = {};
    desc.emissive = glm::vec3(1.0f);
    desc.textures[3] = flatTexture({255, 0, 0}, true);
    scene.setMaterial(material, desc);
    const Rgba8 glow = at(renderOnce(device, *renderer, scene, kTopView, *target), center);
    CHECK(glow.r > 120 && glow.g < 8 && glow.b < 8, "emissive map: %u %u %u", glow.r, glow.g, glow.b);
}

// At this distance one transmittance texel spans about five receiver pixels. A single
// depth test for the whole footprint left sharp teeth on the console behind a windscreen.
QUENCH_TEST(renderer_glazing_filters_depth_per_texel) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.sky = false;
    settings.shadowCascades = 1;
    settings.shadowMapSize = 256;
    settings.shadowDistance = 9.f;
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const View view = lookAt({0, 1.5f, 0}, {0, 0, 0}, {0, 0, -1});
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(.55f, .55f, .55f, 1), .roughness = .93f});
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(4))), .material = grey});
    // The camera is beside the vertical panel. Only its shadow is in the measured area.
    const MaterialId pane = scene.addMaterial(
        {.baseColor = glm::vec4(.5f, .5f, .5f, .68f), .blend = BlendMode::AlphaBlend, .doubleSided = true});
    const glm::mat4 place = glm::rotate(glm::translate(glm::mat4(1), {-.41f, .84f, 0}), glm::radians(90.f), {0, 0, 1});
    scene.addInstance({.mesh = addMesh(scene, planeMesh({1.0f, 3.0f})), .material = pane, .transform = place});
    addSun(scene, glm::normalize(glm::vec3(1.f, -1.f, .75f)));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    for (int filter : {0, 1, 2}) {
        settings.shadowFilter = filter;
        Result<Renderer> renderer = Renderer::create(device, settings);
        REQUIRE(renderer, "%s", renderer.error().c_str());
        if (!renderer->effects().shadowCascades || renderer->effects().translucentShadows != TranslucentShadows::Map)
            QUENCH_SKIP("no translucent shadow maps on this device");
        const auto pixels = renderOnce(device, *renderer, scene, view, *target);
        REQUIRE(pixels.size() == kSize * kSize, "pixels: %zu", pixels.size());
        int largest = 0, low = 255, high = 0;
        for (int y = 9; y < 55; ++y) {
            for (int x = 18; x < 53; ++x) {
                const int red = at(pixels, {x, y}).r;
                low = std::min(low, red);
                high = std::max(high, red);
                largest = std::max(largest, std::abs(red - int(at(pixels, {x, y + 1}).r)));
            }
        }
        std::printf("  filter %d, intensity %d..%d, largest vertical step %d\n", filter, low, high, largest);
        CHECK(high - low >= 24, "see both lit and tinted areas");
        CHECK(largest <= 7, "the glazing casts a continuous shadow along its length, step %d", largest);
    }
}

QUENCH_TEST(renderer_translucent_shadows_follow_opacity) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.sky = false;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().shadowCascades == 0) QUENCH_SKIP("no shadow maps on this device");
    const bool mapped = renderer->effects().translucentShadows == TranslucentShadows::Map;
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId panel = addMesh(scene, planeMesh(glm::vec2(1.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.4f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    // An opaque box away from the panel, and one above it (nearer the sun): neither is tinted by the panel.
    scene.addInstance(
        {.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {-2.0f, 0.4f, -2.5f})});
    scene.addInstance(
        {.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {0.0f, 2.8f, -0.6f})});
    MaterialDesc glass{.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 0.5f), .blend = BlendMode::AlphaBlend};
    const MaterialId glassMaterial = scene.addMaterial(glass);
    const InstanceId caster = scene.addInstance({.mesh = panel, .material = glassMaterial, .transform = kPanelPlace});
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // The panel shadows the ground at x 1..3; the camera sees that part of the ground beside the panel.
    const glm::ivec2 behind = pixelOf(kTopView, {2.0f, 0, 0.4f}), lit = pixelOf(kTopView, {-2.5f, 0, 2.0f}),
                     boxShadow = pixelOf(kTopView, {-1.35f, 0, -2.5f}),
                     boxTop = pixelOf(kTopView, {-0.3f, 3.2f, -0.6f});
    for (const glm::ivec2 p : {behind, lit, boxShadow, boxTop})
        REQUIRE(p.x >= 0 && p.y >= 0 && p.x < int(kSize) && p.y < int(kSize), "pixel %d,%d in the target", p.x, p.y);
    scene.setVisible(caster, false);
    const std::vector<Rgba8> without = renderOnce(device, *renderer, scene, kTopView, *target);
    REQUIRE(without.size() == kSize * kSize, "%zu pixels", without.size());
    CHECK(renderer->stats().transmittanceDraws == 0, "no translucent casters, no transmittance draws");
    const glm::vec3 open = sceneValue(at(without, behind));
    REQUIRE(open.r > 0.2f, "the ground is lit: %f", double(open.r));
    scene.setVisible(caster, true);

    // The light through the caster: its scene value over the value without it, per channel.
    const auto transmitted = [&](const char* what, std::vector<Rgba8>* pixels = nullptr) {
        std::vector<Rgba8> image = renderOnce(device, *renderer, scene, kTopView, *target);
        CHECK(image.size() == kSize * kSize, "%s: %zu pixels", what, image.size());
        if (image.size() != kSize * kSize) return glm::vec3(-1.0f);
        const glm::vec3 t = sceneValue(at(image, behind)) / open;
        std::printf("  %s: transmitted %.3f %.3f %.3f\n", what, double(t.r), double(t.g), double(t.b));
        if (pixels) *pixels = std::move(image);
        return t;
    };
    std::vector<Rgba8> with;
    glm::vec3 t = transmitted("grey, opacity 0.5", &with);
    CHECK(std::abs(t.r - 0.5f) < 0.06f && std::abs(t.g - 0.5f) < 0.06f && std::abs(t.b - 0.5f) < 0.06f,
          "opacity 0.5 passes half the light: %.3f %.3f %.3f", double(t.r), double(t.g), double(t.b));
    if (mapped)
        CHECK(renderer->stats().transmittanceInstances >= 1 && renderer->stats().transmittanceDraws >= 1,
              "transmittance draws %u", renderer->stats().transmittanceDraws);
    // Opaque casters and receivers in front of the panel are as without it.
    for (const glm::ivec2 p : {lit, boxShadow, boxTop})
        CHECK(std::abs(sum(at(with, p)) - sum(at(without, p))) <= 3, "pixel %d,%d unchanged: %d vs %d", p.x, p.y,
              sum(at(with, p)), sum(at(without, p)));
    CHECK(sum(at(with, boxShadow)) * 10 < sum(at(with, lit)) * 3, "the opaque box shadows: %d vs %d",
          sum(at(with, boxShadow)), sum(at(with, lit)));

    for (const float opacity : {0.25f, 0.75f}) {
        glass.baseColor.a = opacity;
        scene.setMaterial(glassMaterial, glass);
        t = transmitted("grey");
        CHECK(std::abs(t.g - (1.0f - opacity)) < 0.06f, "opacity %.2f passes %.3f", double(opacity), double(t.g));
    }

    // Tinted: a red caster lets more red through. (1 - a) * lerp(1, hue, a) = (0.5, 0.28, 0.28) for this one.
    glass.baseColor = glm::vec4(0.9f, 0.1f, 0.1f, 0.5f);
    scene.setMaterial(glassMaterial, glass);
    t = transmitted("red");
    if (mapped)
        CHECK(std::abs(t.r - 0.5f) < 0.06f && std::abs(t.g - 0.28f) < 0.06f && std::abs(t.b - 0.28f) < 0.06f,
              "red, opacity 0.5: %.3f %.3f %.3f", double(t.r), double(t.g), double(t.b));

    glass.shadows = ShadowMode::Solid;
    scene.setMaterial(glassMaterial, glass);
    t = transmitted("solid");
    CHECK(t.r < 0.05f && t.g < 0.05f, "ShadowMode::Solid blocks the light: %.3f %.3f", double(t.r), double(t.g));
    glass.shadows = ShadowMode::None;
    scene.setMaterial(glassMaterial, glass);
    t = transmitted("none");
    CHECK(std::abs(t.r - 1.0f) < 0.03f && std::abs(t.g - 1.0f) < 0.03f, "ShadowMode::None: %.3f %.3f", double(t.r),
          double(t.g));

    // The fallback: the opacity dithered into the depth map, grey, smoothed by the filter.
    glass.shadows = ShadowMode::Auto;
    glass.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 0.5f);
    scene.setMaterial(glassMaterial, glass);
    settings.translucentShadows = TranslucentShadows::Dithered;
    renderer->setSettings(settings);
    CHECK(renderer->effects().translucentShadows == TranslucentShadows::Dithered, "dithered as asked");
    t = transmitted("dithered");
    CHECK(std::abs(t.g - 0.5f) < 0.2f, "dithered, opacity 0.5 passes about half: %.3f", double(t.g));
    CHECK(renderer->stats().transmittanceDraws == 0 && renderer->stats().shadowDraws >= 2,
          "dithered into the depth: %u transmittance, %u shadow draws", renderer->stats().transmittanceDraws,
          renderer->stats().shadowDraws);
}

QUENCH_TEST(renderer_bloom_spreads_bright_light) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.sky = false;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment dark;
    dark.skyAmbient = dark.groundAmbient = glm::vec3(0.0f);
    dark.skyZenith = dark.skyHorizon = dark.skyGround = glm::vec3(0.0f);
    scene.setEnvironment(dark);
    const MeshId sphere = addMesh(scene, sphereMesh(0.25f, 12, 24));
    const MaterialId glow = scene.addMaterial({.baseColor = glm::vec4(0, 0, 0, 1), .emissive = glm::vec3(40.0f)});
    scene.addInstance({.mesh = sphere, .material = glow});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 0, 4.0f), glm::vec3(0));
    const glm::ivec2 near{kSize / 2 + 9, kSize / 2};
    const int off = sum(at(renderOnce(device, *renderer, scene, view, *target), near));
    settings.bloom = true;
    settings.bloomStrength = 0.2f;
    renderer->setSettings(settings);
    const std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, view, *target);
    const int on = sum(at(pixels, near));
    CHECK(off <= 3, "black beside the sphere without bloom: %d", off);
    CHECK(on > off + 20, "bloom lights the pixels beside the sphere: %d vs %d", on, off);
    CHECK(sum(at(pixels, {kSize / 2, kSize / 2})) > 600, "the sphere is bright");
}

// A speck whose light is not a number (a fault of a game's own numbers, say) stays the few pixels it is: the bloom
// around it is as it was.
QUENCH_TEST(renderer_keeps_a_broken_pixel_small) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.sky = false;
    settings.bloom = true;
    settings.bloomStrength = 0.2f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 0, 4.0f), glm::vec3(0));
    constexpr glm::vec3 kSpeck(0.7f, 0.0f, 0.0f);
    const auto look = [&](float speck) {
        Scene scene(device);
        const auto part = [&](float radius, glm::vec3 at, float glow) {
            const MaterialId paint =
                scene.addMaterial({.baseColor = glm::vec4(0, 0, 0, 1), .emissive = glm::vec3(glow)});
            scene.addInstance({.mesh = addMesh(scene, sphereMesh(radius, 12, 24)),
                               .material = paint,
                               .transform = glm::translate(glm::mat4(1), at)});
        };
        part(4.0f, {0.0f, 0.0f, -6.0f}, 0.35f); // a wall of soft light
        part(0.25f, glm::vec3(0.0f), 40.0f);
        part(0.05f, kSpeck, speck);
        return renderOnce(device, *renderer, scene, view, *target);
    };
    const std::vector<Rgba8> whole = look(0.35f), broken = look(std::numeric_limits<float>::quiet_NaN());
    int darker = 0;
    const glm::ivec2 middle = pixelOf(view, kSpeck);
    for (int y = -4; y <= 4; ++y)
        for (int x = -4; x <= 4; ++x) {
            const glm::ivec2 p = middle + glm::ivec2(x, y);
            darker += sum(at(broken, p)) + 24 < sum(at(whole, p));
        }
    std::printf("  %d of the 81 pixels around it darker\n", darker);
    CHECK(darker <= 6, "only the speck itself is dark: %d pixels", darker);
}

QUENCH_TEST(renderer_runs_game_passes_in_stage_order) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.shadowCascades = 2;
    settings.shadowMapSize = 256;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    const int cascades = renderer->effects().shadowCascades;
    std::string order;
    const auto record = [&order](const char* tag) {
        return [&order, tag](PassContext& c) {
            order += tag;
            if (c.cascade >= 0) order += std::to_string(c.cascade);
            order += ' ';
            CHECK(c.pass || std::string(tag) == "post", "%s: an open pass", tag);
        };
    };
    renderer->addPass(PassStage::Overlay, "overlay", record("overlay"));
    renderer->addPass(PassStage::Opaque, "opaque", record("opaque"));
    const PassId removed = renderer->addPass(PassStage::Opaque, "removed", record("removed"));
    renderer->addPass(PassStage::PostHdr, "post", record("post"));
    renderer->addPass(PassStage::Transparent, "transparent", record("transparent"));
    renderer->addPass(PassStage::Shadow, "shadow", record("shadow"));
    renderer->removePass(removed);
    Scene scene(device);
    addSun(scene, glm::vec3(0.2f, -1.0f, 0.1f));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    renderOnce(device, *renderer, scene, lookAt(glm::vec3(0, 1, 3), glm::vec3(0)), *target);
    std::string expected;
    for (int c = 0; c < cascades; ++c) expected += "shadow" + std::to_string(c) + " ";
    expected += "opaque transparent post overlay ";
    CHECK(order == expected, "order '%s', expected '%s'", order.c_str(), expected.c_str());
}

QUENCH_TEST(renderer_custom_surface_shader) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.shadowCascades = 1;
    settings.shadowMapSize = 256;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<SurfaceId> surface =
        renderer->addSurface({.vertexShader = shaders::render_test.find("surface_vs"),
                              .fragmentShader = shaders::render_test.find("surface_fs"),
                              .shadowVertexShader = shaders::render_test.find("surface_shadow_vs"),
                              .name = "flat"});
    REQUIRE(surface, "%s", surface.error().c_str());
    CHECK(!renderer->addSurface({.vertexShader = shaders::render_test.find("surface_fs")}), "a fragment shader as the "
                                                                                            "vertex shader is refused");
    Scene scene(device);
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    MaterialDesc material{.surface = *surface};
    material.params[0] = glm::vec4(0.0f, 4.0f, 0.0f, 0.0f);
    const MaterialId green = scene.addMaterial(material);
    // The vertex hook lifts the box by custom.y = 1: it is drawn around y = 1, not at the origin.
    scene.addInstance({.mesh = box, .material = green, .custom = glm::vec4(0.0f, 1.0f, 0.0f, 0.0f)});
    addSun(scene, glm::vec3(-0.2f, -1.0f, -0.3f));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 1.0f, 4.0f), glm::vec3(0, 1.0f, 0));
    const std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, view, *target);
    const Rgba8 c = at(pixels, pixelOf(view, glm::vec3(0, 1.0f, 0.5f)));
    CHECK(c.g > 200 && c.r < 60 && c.b < 60, "the surface shader's emissive green: %d %d %d", c.r, c.g, c.b);
    const Rgba8 below = at(pixels, pixelOf(view, glm::vec3(0, 0.2f, 0.5f)));
    CHECK(below.g < 200 || below.b > 60, "nothing at the unlifted place: %d %d %d", below.r, below.g, below.b);
}

// QUENCH_SURFACE_LOCAL: what the function reads of the mesh's own frame stays with the mesh when it moves and turns,
// two kilometres from the origin as well.
QUENCH_TEST(renderer_surface_local_position) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<SurfaceId> surface = renderer->addSurface({.vertexShader = shaders::render_local.find("surface_vs"),
                                                      .fragmentShader = shaders::render_local.find("surface_fs"),
                                                      .name = "local"});
    REQUIRE(surface, "%s", surface.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // The shader paints x > 0 red, y > 0 green, and blue where the face looks along +z of the mesh.
    const auto look = [&](const glm::mat4& model, glm::vec3 point) {
        Scene scene(device);
        const MaterialId material = scene.addMaterial({.surface = *surface});
        scene.addInstance({.mesh = addMesh(scene, boxMesh(glm::vec3(0.5f))), .material = material, .transform = model});
        const glm::vec3 centre(model[3]);
        const View view = lookAt(centre + glm::vec3(model * glm::vec4(0, 0, 4, 0)), centre);
        return at(renderOnce(device, *renderer, scene, view, *target),
                  pixelOf(view, glm::vec3(model * glm::vec4(point, 1))));
    };
    const glm::mat4 turned = glm::rotate(glm::translate(glm::mat4(1), glm::vec3(1500, 3, -2200)), 0.7f,
                                         glm::normalize(glm::vec3(0.2f, 1, 0.1f)));
    for (const glm::mat4& model : {glm::mat4(1), turned}) {
        const Rgba8 both = look(model, {0.25f, 0.25f, 0.5f}), none = look(model, {-0.25f, -0.25f, 0.5f});
        CHECK(both.r > 200 && both.g > 200 && both.b > 200, "right and up: %d %d %d", both.r, both.g, both.b);
        CHECK(none.r < 60 && none.g < 60 && none.b > 200, "left and down: %d %d %d", none.r, none.g, none.b);
    }
}

// Black scene, no lamps. Only local specular (red) and diffuse (blue) can reach the eye.
QUENCH_TEST(renderer_surface_environment) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<SurfaceId> surface = renderer->addSurface({.vertexShader = shaders::render_test.find("surface_vs"),
                                                      .fragmentShader = shaders::render_test.find("surface_fs"),
                                                      .name = "local environment"});
    REQUIRE(surface, "%s", surface.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    MaterialDesc local{.surface = *surface};
    local.params[2] = {0, 0, .5f, 1};
    local.params[3] = {20, 0, 0, 1};
    const auto material = scene.addMaterial(local);
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(4))), .material = material});
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const auto center = [&]() {
        return at(renderOnce(device, *renderer, scene, kTopView, *target), glm::ivec2(kSize / 2));
    };
    const auto both = center();
    local.params[3].a = 0;
    scene.setMaterial(material, local);
    const auto blue = center();
    local.params[2].a = 0;
    scene.setMaterial(material, local);
    const auto dark = center();
    CHECK(both.r > 50 && both.b > 100 && both.g < 12, "missing local radiance: %d %d %d", both.r, both.g, both.b);
    CHECK(blue.r < 12 && blue.b > 100 && blue.g < 12, "local specular weight: %d %d %d", blue.r, blue.g, blue.b);
    CHECK(sum(dark) < 6, "local light survived disabling: %d", sum(dark));
}

// quench/Wind.hlsli: a stem 0.5 m above its root at 10 m stands upright without a weather and in a calm, and bends
// downwind (about 0.77 radians at its top in the 9.7 m/s at 10.5 m of a 20 m/s wind) either way the wind blows.
QUENCH_TEST(renderer_wind_sways_plants) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.shadowCascades = 1;
    settings.shadowMapSize = 256;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<SurfaceId> surface =
        renderer->addSurface({.vertexShader = shaders::render_sway.find("surface_vs"),
                              .fragmentShader = shaders::render_sway.find("surface_fs"),
                              .shadowVertexShader = shaders::render_sway.find("surface_shadow_vs"),
                              .name = "sway",
                              .deformShader = shaders::render_sway.find("surface_deform_cs")});
    REQUIRE(surface, "%s", surface.error().c_str());
    Scene scene(device);
    MaterialDesc material{.surface = *surface};
    material.params[0] = glm::vec4(0.0f, 4.0f, 0.0f, 0.0f);
    auto stem = boxMesh(glm::vec3(0.1f, 0.5f, 0.1f));
    auto stemDesc = stem.desc();
    stemDesc.computeDeformation = true;
    auto stemId = scene.addMesh(stemDesc);
    REQUIRE(stemId, "%s", stemId.error().c_str());
    scene.addInstance({.mesh = *stemId,
                       .material = scene.addMaterial(material),
                       .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 10.0f, 0.0f)),
                       .custom = glm::vec4(0.5f, 1.0f, 0.0f, 0.0f)});
    addSun(scene, glm::vec3(-0.2f, -1.0f, -0.3f));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 10.2f, 2.5f), glm::vec3(0, 10.2f, 0));
    const auto green = [](Rgba8 c) { return c.g > 150 && c.r < 80 && c.b < 80; };
    const glm::ivec2 upright = pixelOf(view, glm::vec3(0.0f, 10.45f, 0.1f));
    const auto bentAt = [&](float side) { return pixelOf(view, glm::vec3(0.232f * side, 10.326f, 0.1f)); };

    std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(green(at(pixels, upright)) && !green(at(pixels, bentAt(1.0f))), "upright without a weather");
    weather::Settings calm{.coverage = 0.0f, .cirrus = 0.0f};
    calm.wind.speed = 0.0f;
    scene.setWeather(weather::Weather(calm));
    pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(green(at(pixels, upright)) && !green(at(pixels, bentAt(1.0f))), "upright in a calm");
    for (const float side : {1.0f, -1.0f}) {
        weather::Settings windy = calm;
        windy.wind = {.direction = {side, 0.0f}, .speed = 20.0f};
        scene.setWeather(weather::Weather(windy));
        pixels = renderOnce(device, *renderer, scene, view, *target);
        settings.surfaceVertexBudget = 1024;
        renderer->setSettings(settings);
        const auto shared = renderOnce(device, *renderer, scene, view, *target);
        if (device.caps().computeShaders && renderer->effects().shadowCascades)
            CHECK(renderer->stats().sharedSurfaceVertices == stem.vertices.size(), "deform once for both passes");
        CHECK(!std::memcmp(pixels.data(), shared.data(), kSize * kSize * sizeof(Rgba8)), "same wind with compute");
        settings.surfaceVertexBudget = 1;
        renderer->setSettings(settings);
        renderOnce(device, *renderer, scene, view, *target);
        CHECK(!renderer->stats().sharedSurfaceVertices, "over budget uses vertex path");
        const Rgba8 top = at(pixels, upright), bent = at(pixels, bentAt(side)), other = at(pixels, bentAt(-side));
        CHECK(!green(top) && green(bent) && !green(other),
              "wind toward %+.0f x: upright place %d %d %d, downwind %d %d %d, upwind %d %d %d", double(side), top.r,
              top.g, top.b, bent.r, bent.g, bent.b, other.r, other.g, other.b);
    }
    // quenchWindSwayAbout with the root below each vertex: the same stem a metre from its object's origin (a blade in
    // a patch of grass) bends about its own foot as before, not about the origin (which would sink its top by 0.7 m).
    Scene patch(device);
    MeshData offStem = boxMesh(glm::vec3(0.1f, 0.5f, 0.1f));
    for (Vertex& v : offStem.vertices) v.position.x += 1.0f;
    patch.addInstance({.mesh = addMesh(patch, offStem),
                       .material = patch.addMaterial(material),
                       .transform = glm::translate(glm::mat4(1.0f), glm::vec3(-1.0f, 10.0f, 0.0f)),
                       .custom = glm::vec4(0.5f, 1.0f, 0.0f, 1.0f)});
    addSun(patch, glm::vec3(-0.2f, -1.0f, -0.3f));
    weather::Settings windy = calm;
    windy.wind = {.direction = {1.0f, 0.0f}, .speed = 20.0f};
    patch.setWeather(weather::Weather(windy));
    pixels = renderOnce(device, *renderer, patch, view, *target);
    const Rgba8 top = at(pixels, upright), bent = at(pixels, bentAt(1.0f));
    CHECK(!green(top) && green(bent), "rooted below each vertex: upright place %d %d %d, downwind %d %d %d", top.r,
          top.g, top.b, bent.r, bent.g, bent.b);

    // With no turbulence or leaf flutter a stiff tree still flexes its outer branches in strong wind.
    Scene tree(device);
    tree.addInstance({.mesh = addMesh(tree, boxMesh(glm::vec3(.35f, .5f, .1f))),
                      .material = tree.addMaterial(material),
                      .transform = glm::translate(glm::mat4(1.f), glm::vec3(0, 10, 0)),
                      .custom = glm::vec4(.5f, 8.f, 0.f, 0.f)});
    addSun(tree, glm::vec3(-.2f, -1.f, -.3f));
    const auto changedPixels = [&](float speed) {
        windy.wind.speed = speed;
        weather::Weather air(windy);
        tree.setWeather(air);
        const auto first = renderOnce(device, *renderer, tree, view, *target);
        air.setTime(.8);
        tree.setWeather(air);
        const auto second = renderOnce(device, *renderer, tree, view, *target);
        int changed = 0;
        for (std::size_t i = 0; i < first.size(); ++i)
            if (green(first[i]) != green(second[i])) ++changed;
        return changed;
    };
    CHECK(changedPixels(5.f) == 0, "steady tree in a constant breeze");
    CHECK(changedPixels(50.f) > 0, "branches move even in a steady gale");
}

QUENCH_TEST(renderer_srgb_and_unorm_targets_match) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId sphere = addMesh(scene, sphereMesh(0.8f, 16, 32));
    scene.addInstance({.mesh = sphere, .material = scene.addMaterial({.roughness = 0.4f})});
    addSun(scene, glm::vec3(-0.4f, -1.0f, -0.6f));
    const View view = lookAt(glm::vec3(0, 0.5f, 3.0f), glm::vec3(0));
    std::vector<std::byte> images[2];
    int i = 0;
    for (const gpu::TextureFormat format : {gpu::TextureFormat::Rgba8Unorm, gpu::TextureFormat::Rgba8UnormSrgb}) {
        Result<gpu::Texture> target = makeTarget(device, format);
        REQUIRE(target, "%s", target.error().c_str());
        gpu::CommandBuffer commands = device.acquireCommandBuffer();
        renderer->render(scene, view, commands, *target);
        REQUIRE(commands.submit(), "submit");
        Result<std::vector<std::byte>> bytes = device.download({.texture = *target});
        REQUIRE(bytes, "%s", bytes.error().c_str());
        images[i++] = std::move(*bytes);
    }
    REQUIRE(images[0].size() == images[1].size(), "sizes");
    int worst = 0;
    for (std::size_t k = 0; k < images[0].size(); ++k)
        worst = std::max(worst, std::abs(int(images[0][k]) - int(images[1][k])));
    CHECK(worst <= 4, "UNORM and sRGB targets hold the same display values (largest difference %d)", worst);
}

namespace {

float halfToFloat(std::uint16_t h) {
    const int exponent = (h >> 10) & 0x1f, mantissa = h & 0x3ff;
    const float value =
        exponent == 0 ? std::ldexp(float(mantissa), -24) : std::ldexp(float(mantissa | 0x400), exponent - 25);
    return (h & 0x8000) ? -value : value;
}

// The rgb values of an Rgba16Float target.
std::vector<glm::vec3> readRgb16f(gpu::Device& device, const gpu::Texture& target) {
    Result<std::vector<std::byte>> bytes = device.download({.texture = target});
    CHECK(bytes && bytes->size() == std::size_t(kSize) * kSize * 8, "download");
    std::vector<glm::vec3> pixels;
    if (!bytes || bytes->size() != std::size_t(kSize) * kSize * 8) return pixels;
    for (std::size_t i = 0; i < std::size_t(kSize) * kSize; ++i) {
        std::uint16_t h[3];
        std::memcpy(h, bytes->data() + i * 8, sizeof(h));
        pixels.emplace_back(halfToFloat(h[0]), halfToFloat(h[1]), halfToFloat(h[2]));
    }
    return pixels;
}

} // namespace

QUENCH_TEST(renderer_hdr_output_extends_highlights) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId sphere = addMesh(scene, sphereMesh(0.6f, 16, 32));
    scene.addInstance({.mesh = sphere,
                       .material = scene.addMaterial({.roughness = 0.4f}),
                       .transform = glm::translate(glm::mat4(1.0f), {-0.7f, 0, 0})});
    const MaterialId glow =
        scene.addMaterial({.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), .emissive = glm::vec3(40.0f, 24.0f, 8.0f)});
    scene.addInstance({.mesh = sphere, .material = glow, .transform = glm::translate(glm::mat4(1.0f), {0.7f, 0, 0})});
    addSun(scene, glm::vec3(-0.4f, -1.0f, -0.6f));
    const View view = lookAt(glm::vec3(0, 0.3f, 3.0f), glm::vec3(0));
    const glm::ivec2 glowPixel = pixelOf(view, glm::vec3(0.7f, 0, 0.6f));

    Result<gpu::Texture> sdrTarget = makeTarget(device);
    Result<gpu::Texture> hdrTarget = makeTarget(device, gpu::TextureFormat::Rgba16Float);
    REQUIRE(sdrTarget && hdrTarget, "targets");
    const std::vector<Rgba8> sdr = renderOnce(device, *renderer, scene, view, *sdrTarget);
    const auto renderHdr = [&](float headroom) {
        gpu::CommandBuffer commands = device.acquireCommandBuffer();
        renderer->render(scene, view, commands, *hdrTarget,
                         {.composition = gpu::SwapchainComposition::HdrExtendedLinear, .headroom = headroom});
        CHECK(commands.submit(), "submit");
        return readRgb16f(device, *hdrTarget);
    };
    const std::vector<glm::vec3> flat = renderHdr(1.0f);
    const std::vector<glm::vec3> hdr = renderHdr(4.0f);
    REQUIRE(sdr.size() == flat.size() && flat.size() == hdr.size(), "pixel counts %zu %zu %zu", sdr.size(), flat.size(),
            hdr.size());

    // Headroom 1 is the SDR image in linear values; below the knee HDR adds nothing.
    int worstFlat = 0;
    float worstBelow = 0.0f, peak = 0.0f;
    for (std::size_t i = 0; i < sdr.size(); ++i) {
        const glm::vec3 encoded = glm::pow(glm::clamp(flat[i], 0.0f, 1.0f), glm::vec3(1.0f / 2.2f)) * 255.0f;
        worstFlat = std::max({worstFlat, std::abs(int(std::lround(encoded.r)) - sdr[i].r),
                              std::abs(int(std::lround(encoded.g)) - sdr[i].g),
                              std::abs(int(std::lround(encoded.b)) - sdr[i].b)});
        if (std::max({flat[i].r, flat[i].g, flat[i].b}) < kHdrKnee * 0.95f)
            worstBelow = std::max(worstBelow, glm::length(hdr[i] - flat[i]));
        peak = std::max({peak, hdr[i].r, hdr[i].g, hdr[i].b});
    }
    CHECK(worstFlat <= 2, "headroom 1 matches the SDR target (largest difference %d levels)", worstFlat);
    CHECK(worstBelow < 2e-3f, "below the knee HDR equals SDR (largest difference %f)", double(worstBelow));
    const glm::vec3 g = hdr[std::size_t(glowPixel.y) * kSize + std::size_t(glowPixel.x)];
    CHECK(peak <= 4.0f + 1e-2f && g.r > 2.0f && g.r > g.b, "the emissive sphere above paper white: %f %f %f (peak %f)",
          double(g.r), double(g.g), double(g.b), double(peak));
}

QUENCH_TEST(renderer_tone_curves_match_the_cpu_curves) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.sky = false; // the background is the clear color, tone-mapped like the scene
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Result<gpu::Texture> sdrTarget = makeTarget(device);
    Result<gpu::Texture> hdrTarget = makeTarget(device, gpu::TextureFormat::Rgba16Float);
    REQUIRE(sdrTarget && hdrTarget, "targets");
    const View view = lookAt(glm::vec3(0, 0, 3), glm::vec3(0));
    const std::size_t centre = std::size_t(kSize / 2) * kSize + kSize / 2;
    constexpr float kHeadroom = 4.0f;
    for (const ToneCurve curve : {ToneCurve::Aces, ToneCurve::Agx}) {
        for (const float value : {0.05f, 0.3f, 1.0f, 3.0f, 12.0f, 60.0f}) {
            settings.toneCurve = curve;
            settings.clearColor = glm::vec3(value, value * 0.6f, value * 0.3f);
            Environment env;
            if (value == 1.0f) env.whiteBalance = {1.18f, 0.79f};
            scene.setEnvironment(env);
            const glm::vec3 balanced = settings.clearColor * glm::vec3(env.whiteBalance.x, 1.0f, env.whiteBalance.y);
            renderer->setSettings(settings);
            const Rgba8 sdr = at(renderOnce(device, *renderer, scene, view, *sdrTarget), {kSize / 2, kSize / 2});
            const glm::vec3 want = glm::pow(toneMapSdr(curve, balanced), glm::vec3(1.0f / 2.2f)) * 255.0f;
            const int worst =
                std::max({std::abs(sdr.r - int(std::lround(want.r))), std::abs(sdr.g - int(std::lround(want.g))),
                          std::abs(sdr.b - int(std::lround(want.b)))});
            CHECK(worst <= 1, "curve %d, scene %f: SDR %d %d %d, the CPU curve %.1f %.1f %.1f", int(curve),
                  double(value), sdr.r, sdr.g, sdr.b, double(want.r), double(want.g), double(want.b));

            gpu::CommandBuffer commands = device.acquireCommandBuffer();
            renderer->render(scene, view, commands, *hdrTarget,
                             {.composition = gpu::SwapchainComposition::HdrExtendedLinear, .headroom = kHeadroom});
            REQUIRE(commands.submit(), "submit");
            const std::vector<glm::vec3> hdr = readRgb16f(device, *hdrTarget);
            REQUIRE(hdr.size() == std::size_t(kSize) * kSize, "%zu pixels", hdr.size());
            const glm::vec3 cpu = toneMapHdr(curve, balanced, kHeadroom);
            const glm::vec3 d = glm::abs(hdr[centre] - cpu);
            CHECK(std::max({d.r, d.g, d.b}) <= 0.004f + 0.002f * std::max({cpu.r, cpu.g, cpu.b}),
                  "curve %d, scene %f: HDR %f %f %f, the CPU curve %f %f %f", int(curve), double(value),
                  double(hdr[centre].r), double(hdr[centre].g), double(hdr[centre].b), double(cpu.r), double(cpu.g),
                  double(cpu.b));
        }
    }
}

QUENCH_TEST(renderer_night_sky) {
    QUENCH_GPU_DEVICE(device);
    auto renderer = Renderer::create(device, plainSettings());
    auto target = makeTarget(device);
    REQUIRE(renderer && target, "renderer and target");
    Scene scene(device);
    auto env = sunOnly();
    const auto direction = skyDirection(45.f, 0.f);
    auto view = lookAt(glm::vec3(0), direction);
    const auto draw = [&] {
        scene.setEnvironment(env);
        return renderOnce(device, *renderer, scene, view, *target);
    };
    const auto dark = draw();
    env.starIntensity = 1.f;
    const auto stars = draw();
    view.view = glm::translate(view.view, glm::vec3(170.f, 30.f, -470.f));
    const auto moved = draw();
    REQUIRE(dark.size() == kSize * kSize && stars.size() == dark.size() && moved.size() == dark.size(), "sky frames");
    int points = 0, changed = 0;
    for (std::size_t i = 0; i < stars.size(); ++i) {
        points += sum(stars[i]) > sum(dark[i]) + 60;
        changed += std::abs(sum(stars[i]) - sum(moved[i])) > 8;
    }
    CHECK(points >= 2 && points < 300 && changed == 0, "%d star pixels, %d changed on translation", points, changed);

    // The three belt stars of Orion at the catalogue's latitude and sidereal time.
    // A mirrored or random sky can pass the density check above.
    view = lookAt(glm::vec3(0), skyDirection(28.94f, 106.52f));
    view.fovY = 0.076f;
    const auto orion = draw();
    REQUIRE(orion.size() == dark.size(), "Orion frame");
    auto distance = plainSettings();
    distance.distanceDetail = {.start = 35.f, .end = 110.f, .blur = true};
    renderer->setSettings(distance);
    const auto focused = draw();
    REQUIRE(focused.size() == dark.size(), "Orion with distance blur");
    renderer->setSettings(plainSettings());
    for (const auto& star :
         {skyDirection(30.30f, 106.21f), skyDirection(28.94f, 106.52f), skyDirection(27.59f, 106.61f)}) {
        const auto centre = pixelOf(view, star);
        int peak = 0;
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i) peak = std::max(peak, sum(at(orion, centre + glm::ivec2(i, j))));
        CHECK(peak > 60, "belt star at %d, %d has brightness %d", centre.x, centre.y, peak);
        CHECK(std::abs(sum(at(focused, centre)) - sum(at(orion, centre))) <= 3,
              "distance blur preserves star at %d, %d", centre.x, centre.y);
    }

    view = lookAt(glm::vec3(0), direction);
    env.starIntensity = 0.f;
    env.moonDisc = true;
    env.sunDisc = glm::vec3(1.f);
    env.sunAngularRadius = 0.05f;
    addSun(scene, -direction);
    view.fovY = 0.2f;
    const auto moon = draw();
    REQUIRE(moon.size() == dark.size(), "moon frame");
    CHECK(sum(at(moon, {32, 32})) > 320 && sum(at(moon, {1, 1})) < 200, "localized lunar disc");
    // Across the unlit limb, scattered light must continue without a black rim.
    const int shadow = sum(at(moon, {46, 32}));
    const int halo = sum(at(moon, {49, 32}));
    CHECK(shadow >= halo - 3 && shadow < halo + 15, "dark limb against halo: %d vs %d", shadow, halo);
    env.sunDisc = glm::vec3(0.f);
    const auto faded = draw();
    REQUIRE(faded.size() == dark.size(), "faded moon");
    CHECK(sum(at(faded, {32, 32})) == 0, "no disc after moonset");
}

QUENCH_TEST(renderer_sun_disc_outshines_its_glow) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    // A low sun, where the scattering sky's glow at the sun is brighter than the palette's disc radiance.
    const glm::vec3 towardSun = skyDirection(9.0f, 0.0f);
    const Daylight day = daylightFor(towardSun);
    scene.setEnvironment(day.environment);
    scene.addLight({.type = LightType::Directional, .color = day.sunColor, .direction = -towardSun});
    const View view = {
        .view = glm::lookAt(glm::vec3(0.0f), towardSun, glm::vec3(0, 1, 0)), .fovY = 0.2f, .nearPlane = 0.1f};
    const std::size_t centre = std::size_t(kSize / 2) * kSize + kSize / 2;
    const float discPixels =
        std::tan(day.environment.sunAngularRadius) / std::tan(view.fovY * 0.5f) * float(kSize / 2) + 2.0f;
    const auto outsideDisc = [discPixels](std::size_t i) {
        const float dx = float(int(i % kSize) - int(kSize / 2)), dy = float(int(i / kSize) - int(kSize / 2));
        return dx * dx + dy * dy > discPixels * discPixels;
    };

    Result<gpu::Texture> sdrTarget = makeTarget(device);
    Result<gpu::Texture> hdrTarget = makeTarget(device, gpu::TextureFormat::Rgba16Float);
    REQUIRE(sdrTarget && hdrTarget, "targets");
    const std::vector<Rgba8> sdr = renderOnce(device, *renderer, scene, view, *sdrTarget);
    REQUIRE(sdr.size() == std::size_t(kSize) * kSize, "%zu pixels", sdr.size());
    int brightestSky = 0;
    for (std::size_t i = 0; i < sdr.size(); ++i)
        if (outsideDisc(i)) brightestSky = std::max(brightestSky, sum(sdr[i]));
    CHECK(sum(sdr[centre]) >= brightestSky && sum(sdr[centre]) >= 3 * 250,
          "SDR: the disc is near white and not darker than its glow: %d %d %d, brightest sky %d", sdr[centre].r,
          sdr[centre].g, sdr[centre].b, brightestSky);

    gpu::CommandBuffer commands = device.acquireCommandBuffer();
    renderer->render(scene, view, commands, *hdrTarget,
                     {.composition = gpu::SwapchainComposition::HdrExtendedLinear, .headroom = 8.0f});
    REQUIRE(commands.submit(), "submit");
    const std::vector<glm::vec3> hdr = readRgb16f(device, *hdrTarget);
    REQUIRE(hdr.size() == sdr.size(), "%zu pixels", hdr.size());
    float glow = 0.0f;
    for (std::size_t i = 0; i < hdr.size(); ++i)
        if (outsideDisc(i)) glow = std::max({glow, hdr[i].r, hdr[i].g, hdr[i].b});
    const glm::vec3 disc = hdr[centre];
    CHECK(std::min({disc.r, disc.g, disc.b}) > 1.25f * glow,
          "HDR (headroom 8): the disc %f %f %f well above the brightest glow %f", double(disc.r), double(disc.g),
          double(disc.b), double(glow));
}

// The view rays of the sky and the clouds keep their precision far from the world's origin. The sky is a function of
// the direction, and hardly of the height that lowers the horizon, so a low sun seen through TAA's jittered frames
// looks the same from the origin, from 3 km up and from 20 km away; and the clouds seen from 3 km up, over their tops,
// do not change when the camera rises by a millimetre (rays taken from the near plane minus the camera's position were
// off by about 2 mrad at 3 km, differently in every frame of the jitter, and the sea of clouds below shook).
QUENCH_TEST(renderer_view_rays_far_from_the_origin) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.antiAliasing = AntiAliasing::Taa;
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // TAA's whole jitter sequence from a renderer of its own.
    const auto frames = [&](Scene& scene, const View& view) {
        std::vector<std::vector<Rgba8>> out;
        Result<Renderer> renderer = Renderer::create(device, settings);
        CHECK(renderer, "renderer");
        if (!renderer) return out;
        for (int i = 0; i < 8; ++i) out.push_back(renderOnce(device, *renderer, scene, view, *target));
        return out;
    };
    // The largest channel difference, the mean one and the share of those above 16 levels, frame by frame.
    struct Change {
        int largest;
        double mean, strong;
    };
    const auto compare = [](const std::vector<std::vector<Rgba8>>& a, const std::vector<std::vector<Rgba8>>& b) {
        int largest = 0;
        double total = 0.0;
        std::size_t count = 0, strong = 0;
        for (std::size_t f = 0; f < std::min(a.size(), b.size()); ++f)
            for (std::size_t i = 0; i < std::min(a[f].size(), b[f].size()); ++i)
                for (const int d : {a[f][i].r - b[f][i].r, a[f][i].g - b[f][i].g, a[f][i].b - b[f][i].b}) {
                    largest = std::max(largest, std::abs(d));
                    total += std::abs(d);
                    strong += std::abs(d) > 16;
                    ++count;
                }
        return Change{largest, count > 0 ? total / double(count) : 255.0,
                      count > 0 ? double(strong) / double(count) : 1.0};
    };

    const glm::vec3 towardSun = skyDirection(4.0f, 0.0f);
    const Daylight day = daylightFor(towardSun);
    Scene sky(device);
    sky.setEnvironment(day.environment);
    sky.addLight({.type = LightType::Directional, .color = day.sunColor, .direction = -towardSun});
    const auto sunFrom = [&](glm::vec3 eye) {
        return frames(sky,
                      {.view = glm::lookAt(eye, eye + towardSun, glm::vec3(0, 1, 0)), .fovY = 0.2f, .nearPlane = 0.1f});
    };
    const auto origin = sunFrom(glm::vec3(0.0f));
    for (const glm::vec3 eye : {glm::vec3(0.0f, 3000.0f, 0.0f), glm::vec3(16000.0f, 3000.0f, -12000.0f)}) {
        const auto [largest, mean, strong] = compare(origin, sunFrom(eye));
        std::printf("  the sun from %.0f %.0f %.0f: largest difference %d, mean %.3f\n", double(eye.x), double(eye.y),
                    double(eye.z), largest, mean);
        CHECK(largest <= 4 && mean <= 0.05,
              "the sky from %.0f %.0f %.0f as from the origin: largest difference %d, mean %.3f", double(eye.x),
              double(eye.y), double(eye.z), largest, mean);
    }

    Scene clouds(device);
    clouds.setEnvironment(day.environment);
    clouds.addLight({.type = LightType::Directional, .color = day.sunColor, .direction = -towardSun});
    // Cumulus only, their tops at 2.2 km.
    clouds.setWeather(weather::Weather(
        weather::Settings{.coverage = 0.5f, .typeVariation = 0.0f, .cirrus = 0.0f, .cloudBase = 700.0f}));
    // Toward the horizon, 3 degrees down onto the clouds, from 3 km and from a millimetre higher.
    const glm::vec3 ahead = glm::normalize(glm::vec3(0.4f, -0.052f, -1.0f));
    const auto cloudsFrom = [&](float height) {
        const glm::vec3 eye(0.0f, height, 0.0f);
        return frames(clouds,
                      {.view = glm::lookAt(eye, eye + ahead, glm::vec3(0, 1, 0)), .fovY = 0.3f, .nearPlane = 0.1f});
    };
    for (const Clouds mode : {Clouds::Layer, Clouds::Volumetric, Clouds::Relief}) {
        settings.clouds = mode;
        const auto [largest, mean, strong] = compare(cloudsFrom(3000.0f), cloudsFrom(3000.001f));
        std::printf("  clouds %d from 3 km, the camera a millimetre higher: largest difference %d, mean %.3f, %.2f%% "
                    "above 16 levels\n",
                    int(mode), largest, mean, strong * 100);
        // A marched ray strides through clear air and decides at every step what comes next, so a millimetre can make a
        // few of them meet a wisp or miss it. The picture as a whole stays.
        CHECK(mode == Clouds::Layer ? largest <= 4 && mean <= 0.05 : mean <= 0.3 && strong <= 0.005,
              "clouds %d: a millimetre moves them: largest difference %d, mean %.3f, %.2f%% above 16 levels", int(mode),
              largest, mean, strong * 100);
    }
}

// A raining cumulonimbus overhead (a weather cell in a clear sky): its shadow takes the sun off the ground in every
// cloud mode, the sky cube is drawn whole on the first frame and in turns after it, and with clouds off (the
// default) the weather changes nothing.
QUENCH_TEST(renderer_clouds_shadow_the_ground) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(100.0f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.setEnvironment(sunOnly());
    addSun(scene, glm::normalize(glm::vec3(0.2f, -1.0f, 0.1f)));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 50.0f, 0), glm::vec3(0), glm::vec3(0, 0, -1));
    const glm::ivec2 centre{kSize / 2, kSize / 2};
    const float sunlit = sceneValue(at(renderOnce(device, *renderer, scene, view, *target), centre)).g;

    weather::Weather w(weather::Settings{.coverage = 0.0f, .cirrus = 0.0f});
    w.addCell({.position = {0.0f, 0.0f}, .radius = 4000.0f, .precipitation = 1.0f});
    scene.setWeather(w);
    const std::vector<Rgba8> off = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().clouds == Clouds::Off && sceneValue(at(off, centre)).g == sunlit,
          "clouds are off by default: mode %d, ground %.3f and %.3f", int(renderer->stats().clouds),
          double(sceneValue(at(off, centre)).g), double(sunlit));

    for (const Clouds mode : {Clouds::Volumetric, Clouds::Relief, Clouds::Layer}) {
        settings.clouds = mode;
        settings.skyCubeFacesPerFrame = 2;
        renderer->setSettings(settings);
        const float shaded = sceneValue(at(renderOnce(device, *renderer, scene, view, *target), centre)).g;
        const RenderStats first = renderer->stats();
        CHECK(first.clouds == mode, "mode %d drawn as %d", int(mode), int(first.clouds));
        CHECK(shaded < sunlit * 0.5f && shaded > 0.0f, "mode %d: the ground under the cloud %.3f, in the sun %.3f",
              int(mode), double(shaded), double(sunlit));
        // The cover is the mean over 6 km around the camera, most of it outside the 4 km cell.
        CHECK(first.cloudCover > 0.1f, "mode %d: cover %.3f under the cell", int(mode), double(first.cloudCover));
        if (renderer->effects().skyCube) {
            renderOnce(device, *renderer, scene, view, *target);
            CHECK(first.skyCubeFaces == 6 && renderer->stats().skyCubeFaces == 2, "mode %d: sky cube faces %u, then %u",
                  int(mode), first.skyCubeFaces, renderer->stats().skyCubeFaces);
        }
        std::printf("  clouds %d: ground %.3f under the cell, %.3f in the sun, cover %.3f\n", int(mode), double(shaded),
                    double(sunlit), double(first.cloudCover));
    }
    settings.clouds = Clouds::Volumetric;
    renderer->setSettings(settings);
    scene.clearWeather();
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().clouds == Clouds::Off, "clouds without a weather: %d", int(renderer->stats().clouds));
}

// Without clouds a mirror shows the sky from a cube of it, as bright as the sky itself in that direction, and the cube
// is drawn again only when the sky changes.
QUENCH_TEST(renderer_clear_sky_in_mirrors) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Environment e = sunOnly();
    e.skyZenith = {0.05f, 0.12f, 0.30f};
    e.skyHorizon = {0.20f, 0.26f, 0.32f};
    e.sunGlow = {0.10f, 0.07f, 0.04f};
    e.atmosphere = 0.6f;
    e.fogDensity = 0.0f;
    Scene mirror(device), open(device);
    mirror.addInstance(
        {.mesh = addMesh(mirror, planeMesh(glm::vec2(50.0f))),
         .material = mirror.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 0.02f, .metallic = 1.0f})});
    for (Scene* scene : {&mirror, &open}) {
        scene->setEnvironment(e);
        addSun(*scene, glm::normalize(glm::vec3(0.3f, -0.5f, 0.4f)));
    }
    const auto middle = [&](Scene& scene, const glm::vec3& eye, const glm::vec3& dir) {
        const std::vector<Rgba8> p = renderOnce(device, *renderer, scene, lookAt(eye, eye + dir), *target);
        return sceneValue(at(p, {kSize / 2, kSize / 2}));
    };
    float least = 1e9f, most = 0.0f;
    for (const float up : {0.04f, 0.15f, 0.5f, 1.4f})
        for (const float bearing : {20.0f, 110.0f, 250.0f}) {
            const float a = glm::radians(bearing);
            const glm::vec3 d(std::sin(a), up, -std::cos(a));
            const glm::vec3 sky = middle(open, glm::vec3(0), d);
            const glm::vec3 seen = middle(mirror, glm::vec3(0, 0.5f, 0), glm::vec3(d.x, -d.y, d.z));
            std::printf("  up %.2f, bearing %3.0f: sky %.3f %.3f %.3f, mirrored %.3f %.3f %.3f\n", double(up),
                        double(bearing), double(sky.r), double(sky.g), double(sky.b), double(seen.r), double(seen.g),
                        double(seen.b));
            for (int i = 0; i < 3; ++i) {
                least = std::min(least, seen[i] / sky[i]);
                most = std::max(most, seen[i] / sky[i]);
            }
        }
    CHECK(least > 0.85f && most < 1.1f, "the mirrored sky is %.3f to %.3f of the sky", double(least), double(most));

    const View view = lookAt(glm::vec3(0, 0.5f, 0), glm::vec3(0, 0, -1));
    renderOnce(device, *renderer, mirror, view, *target);
    renderOnce(device, *renderer, mirror, view, *target);
    CHECK(renderer->stats().skyCubeFaces == 0, "the sky is the same: %u faces drawn", renderer->stats().skyCubeFaces);
    e.skyZenith.b = 0.2f;
    mirror.setEnvironment(e);
    renderOnce(device, *renderer, mirror, view, *target);
    CHECK(renderer->stats().skyCubeFaces == 6, "another sky: %u faces drawn", renderer->stats().skyCubeFaces);
}

// RenderSettings::cloudShadowHeight: the shadow map lies on a plane at that height and holds the clouds above it only,
// with their height. Ground over every cloud top, over a storm cell, is in the sun with the plane at its own height
// and, since 0.14.0, with the plane at y = 0 too (the default: until then it took the shadow of the whole layer below
// it); ground under the cloud base is shaded with the plane at its height and at 0.
QUENCH_TEST(renderer_cloud_shadow_height) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const glm::ivec2 centre{kSize / 2, kSize / 2};
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(100.0f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
    const InstanceId plane = scene.addInstance({.mesh = ground, .material = grey});
    scene.setEnvironment(sunOnly());
    addSun(scene, glm::normalize(glm::vec3(0.2f, -1.0f, 0.1f)));
    weather::Weather w(weather::Settings{.coverage = 0.0f, .cirrus = 0.0f});
    w.addCell({.position = {0.0f, 0.0f}, .radius = 4000.0f, .precipitation = 1.0f});
    // The ground plane at a height, seen from 50 m above it.
    const auto groundAt = [&](float height, bool cloudy, float mapHeight) {
        scene.setTransform(plane, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, height, 0.0f)), true);
        if (cloudy)
            scene.setWeather(w);
        else
            scene.clearWeather();
        settings.clouds = cloudy ? Clouds::Volumetric : Clouds::Off;
        settings.cloudShadowHeight = mapHeight;
        renderer->setSettings(settings);
        const View view = lookAt(glm::vec3(0, height + 50.0f, 0), glm::vec3(0, height, 0), glm::vec3(0, 0, -1));
        return sceneValue(at(renderOnce(device, *renderer, scene, view, *target), centre)).g;
    };
    const float top = weather::Settings{}.cloudTop + 500.0f;
    const float sunlitTop = groundAt(top, false, 0.0f);
    const float underLayer = groundAt(top, true, 0.0f);
    const float overClouds = groundAt(top, true, top);
    std::printf("  ground at %.0f m: %.3f in the sun, %.3f with the plane at 0, %.3f with the plane at its height\n",
                double(top), double(sunlitTop), double(underLayer), double(overClouds));
    CHECK(sunlitTop > 0.0f, "ground in the sun %.3f", double(sunlitTop));
    CHECK(std::abs(underLayer - sunlitTop) <= 0.02f * sunlitTop + 0.004f,
          "the plane at 0: in the sun over the tops %.3f (sun %.3f)", double(underLayer), double(sunlitTop));
    CHECK(std::abs(overClouds - sunlitTop) <= 0.02f * sunlitTop + 0.004f,
          "the plane at the ground: in the sun over the tops %.3f (sun %.3f)", double(overClouds), double(sunlitTop));
    const float low = 300.0f;
    const float sunlitLow = groundAt(low, false, low);
    const float shadedLow = groundAt(low, true, low);
    const float shadedLowFromZero = groundAt(low, true, 0.0f);
    std::printf("  ground at %.0f m: %.3f in the sun, %.3f under the cell with the plane at its height, %.3f at 0\n",
                double(low), double(sunlitLow), double(shadedLow), double(shadedLowFromZero));
    CHECK(shadedLow < sunlitLow * 0.5f && shadedLow > 0.0f, "the plane at %.0f m: under the cell %.3f (sun %.3f)",
          double(low), double(shadedLow), double(sunlitLow));
    CHECK(shadedLowFromZero < sunlitLow * 0.5f && shadedLowFromZero > 0.0f,
          "the plane at 0: under the cell at %.0f m %.3f (sun %.3f)", double(low), double(shadedLowFromZero),
          double(sunlitLow));
}

// Straight down on a closed deck of clouds: nothing under it shows, whichever pass draws it: the ground, a blended mark
// that lies on it (MaterialDesc::onSurface), a pane, a glow and smoke in the air. Over the deck a pane and a glow show.
// From the ground, where nothing else reaches the clouds, it is the other way round. Until 0.44.0 blended materials
// were drawn over the clouds in front of them, and the baked shade under a wood stood out from inside a cloud as the
// outline of its island.
QUENCH_TEST(renderer_clouds_cover_what_is_blended) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.cloudTemporal = false;
    settings.cloudShadows = false;
    settings.particles = ParticleSimulation::Cpu;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment e = sunOnly();
    e.skyAmbient = e.groundAmbient = glm::vec3(0.4f);
    scene.setEnvironment(e);
    addSun(scene, glm::normalize(glm::vec3(0.2f, -1.0f, 0.1f)));
    const MeshId plane = addMesh(scene, planeMesh(glm::vec2(1.0f)));
    const auto lay = [&](MaterialId material, glm::vec3 place, float half) {
        const glm::mat4 at = glm::translate(glm::mat4(1.0f), place);
        return scene.addInstance({.mesh = plane, .material = material, .transform = glm::scale(at, glm::vec3(half))});
    };
    // Neither black nor so light that a glow before it has no room left.
    lay(scene.addMaterial({.baseColor = glm::vec4(glm::vec3(0.18f), 1.0f), .roughness = 1.0f}), glm::vec3(0.0f),
        6000.0f);
    const glm::vec4 dark(0.0f, 0.0f, 0.0f, 0.9f);
    const MaterialId mark =
        scene.addMaterial({.baseColor = dark, .roughness = 1.0f, .blend = BlendMode::AlphaBlend, .onSurface = true});
    const MaterialId pane =
        scene.addMaterial({.baseColor = dark, .roughness = 1.0f, .blend = BlendMode::AlphaBlend, .doubleSided = true});
    particles::ParticleDesc glow;
    glow.maxParticles = 4;
    glow.rate = 0.0f;
    glow.lifetime = {100.0f, 100.0f};
    glow.speed = {0.0f, 0.0f};
    glow.color = glm::vec3(9.0f, 5.0f, 2.0f);
    glow.colorOverLife = particles::ColorCurve(glm::vec4(1.0f));
    glow.softness = glow.nearFade = 0.0f;
    const auto shine = [&](glm::vec3 place, float size) {
        glow.size = {size, size};
        Result<ParticleSystemId> id = scene.addParticles(glow, glm::translate(glm::mat4(1.0f), place));
        CHECK(id, "addParticles: %s", id ? "" : id.error().c_str());
        if (id) scene.burstParticles(*id, 1);
        return id ? *id : ParticleSystemId{};
    };
    // A mark, a pane, a glow and smoke under the deck, and over it a pane and a glow, and others for the view from
    // below.
    const View above = lookAt(glm::vec3(0, 4500.0f, 0), glm::vec3(0), glm::vec3(0, 0, -1));
    const View below = lookAt(glm::vec3(0, 2.0f, 0), glm::vec3(0, 4000.0f, 0), glm::vec3(0, 0, -1));
    const glm::vec3 low[4] = {{-1200, 1, -900}, {1200, 400, -900}, {-1200, 400, 900}, {1200, 400, 900}};
    const glm::vec3 high[2] = {{-120, 4000, 0}, {120, 4000, 0}};
    const glm::vec3 far[2] = {{-900, 4000, 700}, {900, 4000, 700}};
    const InstanceId things[4] = {lay(mark, low[0], 500.0f), lay(pane, low[1], 500.0f), lay(pane, high[0], 40.0f),
                                  lay(pane, far[0], 400.0f)};
    const ParticleSystemId bright[3] = {shine(low[2], 900.0f), shine(high[1], 80.0f), shine(far[1], 800.0f)};
    glow.blend = particles::Blend::Alpha;
    glow.lit = false;
    glow.color = glm::vec3(0.0f);
    const ParticleSystemId glows[4] = {bright[0], bright[1], bright[2], shine(low[3], 900.0f)};
    const auto show = [&](bool on) {
        for (const InstanceId id : things) scene.setVisible(id, on);
        for (const ParticleSystemId id : glows) scene.setParticlesVisible(id, on);
    };
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const weather::Weather deck(weather::Settings{
        .coverage = 1.0f, .type = weather::CloudType::Stratus, .typeVariation = 0.0f, .cirrus = 0.0f});
    // In the mean over a few pixels: the rays of the march begin elsewhere in every frame.
    const auto change = [&](glm::vec3 place, const View& view) {
        int levels[2] = {0, 0};
        for (int i = 0; i < 2; ++i) {
            show(i == 1);
            const std::vector<Rgba8> picture = renderOnce(device, *renderer, scene, view, *target);
            for (int k = 0; k < 49; ++k)
                levels[i] += sum(at(picture, pixelOf(view, place) + glm::ivec2(k % 7 - 3, k / 7 - 3)));
        }
        return std::abs(levels[1] - levels[0]) / 49;
    };
    for (const glm::vec3 place : {low[0], low[1], low[2], low[3], high[0], high[1]})
        CHECK(change(place, above) > 60, "seen in clear air: %d levels", change(place, above));
    // A glow adds less to the bright sky than to the ground.
    for (const glm::vec3 place : far)
        CHECK(change(place, below) > 25, "seen in clear air from the ground: %d levels", change(place, below));
    // A fifth of the clouds' light is lost in the fog before them.
    e.fogDensity = 1e-4f;
    e.fogFalloff = 1e-5f;
    scene.setEnvironment(e);
    scene.setWeather(deck);
    for (const Clouds mode : {Clouds::Volumetric, Clouds::Relief, Clouds::Layer}) {
        settings.clouds = mode;
        renderer->setSettings(settings);
        const int under[4] = {change(low[0], above), change(low[1], above), change(low[2], above),
                              change(low[3], above)};
        const int over[2] = {change(high[0], above), change(high[1], above)};
        if (renderer->stats().clouds != mode) continue; // no volumetric clouds here
        CHECK(renderer->stats().cloudsOverScene, "clouds %d are in front of the ground", int(mode));
        const int beyond[2] = {change(far[0], below), change(far[1], below)};
        std::printf(
            "  clouds %d: under the deck a mark %d, a pane %d, a glow %d, smoke %d levels; over it a pane %d, a "
            "glow %d; over it from the ground a pane %d, a glow %d\n",
            int(mode), under[0], under[1], under[2], under[3], over[0], over[1], beyond[0], beyond[1]);
        // Of the 765 a picture has. The flat sheet lets a little more through, and a glow of nine times white the most.
        const int most = marchedClouds(mode) ? 12 : 60;
        CHECK(std::max({under[0], under[1], under[2], under[3]}) <= most, "clouds %d: nothing shows through the deck",
              int(mode));
        CHECK(std::max(beyond[0], beyond[1]) <= 12, "clouds %d: nor from the ground", int(mode));
        CHECK(std::min(over[0], over[1]) > 15, "clouds %d: what is over the deck shows", int(mode));
    }
}

// Straight down on broken clouds from kilometres above them, through height fog and haze. Behind the thin edge of a
// cloud stands the colour of what lies there, worked out along the ray to far below the ground: the fog's density grows
// there without end, and the clouds had black holes in them.
QUENCH_TEST(renderer_clouds_from_above_through_fog) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.clouds = Clouds::Volumetric;
    settings.cloudTemporal = false;
    settings.cloudResolution = 1;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment e;
    e.fogDensity = 0.0004f;
    e.fogFalloff = 0.02f;
    e.hazeDensity = 4e-5f;
    scene.setEnvironment(e);
    addSun(scene, glm::normalize(glm::vec3(0.5f, -1.0f, 0.1f)));
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(20000.0f)));
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = {0.3f, 0.3f, 0.3f, 1.0f}, .roughness = 1.0f})});
    const weather::Weather broken(weather::Settings{.coverage = 0.45f, .type = weather::CloudType::Towering});
    scene.setWeather(broken);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    for (const float height : {6000.0f, 14000.0f}) {
        const View view = lookAt(glm::vec3(300, height, 200), glm::vec3(300, 0, 200), glm::vec3(0, 0, -1));
        const std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, view, *target);
        if (renderer->stats().clouds != Clouds::Volumetric) QUENCH_SKIP("volumetric clouds unavailable");
        int darkest = 765, brightest = 0;
        for (const Rgba8 p : pixels) {
            darkest = std::min(darkest, sum(p));
            brightest = std::max(brightest, sum(p));
        }
        std::printf("  from %.0f m: %d to %d of 765\n", double(height), darkest, brightest);
        CHECK(darkest > 150, "no holes from %.0f m: the darkest pixel %d", double(height), darkest);
        CHECK(brightest > darkest + 60, "there are clouds: %d to %d", darkest, brightest);
    }
}

// A change of cloud profile invalidates all six reflection faces, even
// on a one-face budget. Keep the sky and weather otherwise identical.
QUENCH_TEST(renderer_marine_clouds_change_sky_and_reflections) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.clouds = Clouds::Volumetric;
    settings.cloudTemporal = false;
    settings.skyCubeFacesPerFrame = 1;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    addSun(scene, glm::normalize(glm::vec3(0.6f, -1.0f, 0.1f)));
    weather::Weather breeze(weather::Settings{.coverage = 0.32f, .type = weather::CloudType::Stratus});
    scene.setWeather(breeze);
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0), skyDirection(18, 123));
    const auto a = renderOnce(device, *renderer, scene, view, *target);
    if (renderer->stats().clouds != Clouds::Volumetric) QUENCH_SKIP("volumetric clouds unavailable");
    settings.marineClouds = true;
    renderer->setSettings(settings);
    const auto b = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(a.size() == kSize * kSize && a.size() == b.size(), "two skies");
    int changed = 0;
    for (std::size_t i = 0; i < a.size(); ++i) changed += std::abs(int(a[i].r) - int(b[i].r)) > 8;
    CHECK(changed > 100, "marine cloud profile changed %d pixels", changed);
    if (renderer->effects().skyCube) {
        CHECK(renderer->stats().skyCubeFaces == 6, "marine sky refreshes the cube");
        renderOnce(device, *renderer, scene, view, *target);
        CHECK(renderer->stats().skyCubeFaces == 1, "one face again after the change");
    }
}

// A cell with a shape has one great heap over it, however clear the field is, that grows with its coverage. The marched
// clouds in relief draw it as well.
QUENCH_TEST(renderer_cell_has_a_heap_of_its_own) {
    QUENCH_GPU_DEVICE(device);
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    for (const Clouds mode : {Clouds::Volumetric, Clouds::Relief}) {
        RenderSettings settings = plainSettings();
        settings.clouds = mode;
        settings.cloudTemporal = false;
        auto renderer = Renderer::create(device, settings);
        REQUIRE(renderer, "%s", renderer.error().c_str());
        // How much of the view toward a cell 9 km away differs from the clear sky.
        const auto seen = [&](float coverage, std::uint32_t shape) {
            Scene scene(device);
            addSun(scene, glm::normalize(glm::vec3(0.6f, -1.0f, 0.1f)));
            const glm::vec3 eye(0.0f, 30.0f, 0.0f);
            const View view = lookAt(eye, eye + skyDirection(16.0f, 0.0f));
            const glm::vec3 to = skyDirection(0.0f, 0.0f);
            weather::Weather sky(weather::Settings{.coverage = 0.0f, .cirrus = 0.0f, .cloudBase = 800.0f});
            scene.setWeather(sky);
            const auto clear = renderOnce(device, *renderer, scene, view, *target);
            sky.addCell({.position = glm::vec2(to.x, to.z) * 9000.0f,
                         .radius = 3400.0f,
                         .type = weather::CloudType::Towering,
                         .coverage = coverage,
                         .shape = shape});
            scene.setWeather(sky);
            const auto with = renderOnce(device, *renderer, scene, view, *target);
            int changed = 0;
            for (std::size_t i = 0; i < std::min(clear.size(), with.size()); ++i)
                changed += std::abs(int(clear[i].r) - int(with[i].r)) > 12;
            return double(changed) / double(kSize * kSize);
        };
        const double none = seen(0.0f, 1);
        if (renderer->stats().clouds != mode) QUENCH_SKIP("volumetric clouds unavailable");
        const double small = seen(0.35f, 1), great = seen(1.0f, 1);
        std::printf("  %s: %.3f of the view without cover, %.3f with a third of it, %.3f with all\n",
                    mode == Clouds::Relief ? "relief" : "volumetric", none, small, great);
        CHECK(none < 0.005, "a cloud without cover: %.3f of the view", none);
        CHECK(great > 0.05, "no heap: %.3f of the view", great);
        CHECK(great > small, "it does not grow: %.3f and %.3f", small, great);
    }
}

// A shower's cell stands in the sky without cover and begins to grow. The other clouds stay what they are: making room
// for a taller one, the renderer once drew all of them anew, from their map from above until the solids were back.
QUENCH_TEST(renderer_growing_cell_keeps_the_sky) {
    QUENCH_GPU_DEVICE(device);
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    RenderSettings settings = plainSettings();
    settings.clouds = Clouds::Volumetric;
    settings.cloudTemporal = false;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    addSun(scene, glm::normalize(glm::vec3(0.3f, -1.0f, 0.1f)));
    // Low cumulus without variation: the field alone needs 4200 m of room, a cumulonimbus 4800.
    weather::Weather sky(weather::Settings{.coverage = 0.45f,
                                           .type = weather::CloudType::Cumulus,
                                           .typeVariation = 0.0f,
                                           .cirrus = 0.0f,
                                           .cloudBase = 800.0f});
    weather::Cell cell{
        .position = {60000.0f, 0.0f}, .radius = 3000.0f, .type = weather::CloudType::Cumulonimbus, .coverage = 0.0f};
    const weather::CellId id = sky.addCell(cell);
    scene.setWeather(sky);
    const View view = lookAt({0, 60, 0}, {4000, 1500, 600});
    std::vector<Rgba8> before, after;
    for (int i = 0; i < 90; ++i) before = renderOnce(device, *renderer, scene, view, *target);
    if (renderer->stats().clouds != Clouds::Volumetric) QUENCH_SKIP("volumetric clouds unavailable");
    cell.coverage = 0.01f;
    sky.setCell(id, cell);
    scene.setWeather(sky);
    after = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(before.size() == kSize * kSize && after.size() == before.size(), "two frames");
    std::vector<Rgba8> later;
    for (int i = 0; i < 90; ++i) later = renderOnce(device, *renderer, scene, view, *target);
    // The march ends higher now and takes its steps at other places: that stays. What comes back later is the jump.
    int atOnce = 0, lasting = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        atOnce += std::abs(int(before[i].r) - int(after[i].r)) > 16;
        lasting += std::abs(int(before[i].r) - int(later[i].r)) > 16;
    }
    std::printf("  a cell 60 km away took on cover: %d of %zu pixels changed at once, %d for good\n", atOnce,
                before.size(), lasting);
    CHECK(atOnce <= lasting + int(before.size()) / 100, "%d pixels jumped, %d of them for good", atOnce, lasting);
}

// A storm is in the air's coordinates. The wind moves the cloud edges even with a fixed
// camera and light. Its reflection cube is refreshed when the sky changes.
QUENCH_TEST(renderer_storm_sky_moves_with_the_wind) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.clouds = Clouds::Volumetric;
    settings.cloudTemporal = false;
    settings.cloudShadows = false;
    settings.cloudResolution = 1;
    settings.skyCubeFacesPerFrame = 1;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment night;
    night.skyZenith = {0.009f, 0.014f, 0.024f};
    night.skyHorizon = {0.054f, 0.08f, 0.137f};
    scene.setEnvironment(night);
    const auto moon = skyDirection(16, 351);
    scene.addLight({.type = LightType::Directional, .color = {0.56f, 0.76f, 1.04f}, .direction = -moon});
    weather::Weather wind(weather::Settings{.coverage = 0.88f, .type = weather::CloudType::Cumulonimbus});
    scene.setWeather(wind);
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0), moon);
    renderOnce(device, *renderer, scene, view, *target);
    if (renderer->stats().clouds != Clouds::Volumetric) QUENCH_SKIP("volumetric clouds unavailable");
    settings.stormSky = true;
    renderer->setSettings(settings);
    const auto a = renderOnce(device, *renderer, scene, view, *target);
    if (renderer->effects().skyCube)
        CHECK(renderer->stats().skyCubeFaces == 6, "the storm replaces the whole sky cube");
    wind.setTime(120);
    scene.setWeather(wind);
    const auto b = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(a.size() == kSize * kSize && b.size() == a.size(), "storm captures");
    int changed = 0, low = 255, high = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        changed += std::abs(int(a[i].b) - int(b[i].b)) > 16;
        low = std::min(low, int(a[i].b));
        high = std::max(high, int(a[i].b));
    }
    CHECK(high - low > 48 && changed > 100, "storm sky blue range %d..%d, %d changed pixels", low, high, changed);
}

// Lightning (RenderSettings::lightning) under a raining cumulonimbus: at a flash the ground under it and the cloud
// overhead are brighter than just before it; nothing with the setting off.
QUENCH_TEST(renderer_lightning_lights_the_storm) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.clouds = Clouds::Layer;
    settings.lightning = true;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(100.0f)));
    scene.addInstance(
        {.mesh = ground,
         .material = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f})});
    scene.setEnvironment(sunOnly());
    addSun(scene, glm::normalize(glm::vec3(0.2f, -1.0f, 0.1f)));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());

    weather::Settings storm{.coverage = 0.0f, .cirrus = 0.0f};
    storm.wind.speed = 0.0f;
    weather::Weather w(storm);
    w.addCell({.position = {0.0f, 0.0f}, .radius = 3200.0f, .precipitation = 1.0f});
    // The first flash to the ground within 2 km that has none in the 1.5 s before it.
    std::vector<weather::Strike> strikes;
    const weather::Strike* found = nullptr;
    for (double t = 60.0; t < 3600.0 && !found; t += 60.0) {
        w.strikes({0.0f, 0.0f}, 30000.0f, t - 60.0, t, strikes);
        for (std::size_t i = 0; i < strikes.size() && !found; ++i) {
            const bool alone =
                i == 0 ? strikes[i].time - (t - 60.0) > 1.5 : strikes[i].time - strikes[i - 1].time > 1.5;
            if (alone && strikes[i].ground && glm::length(strikes[i].position) < 2000.0f) found = &strikes[i];
        }
    }
    REQUIRE(found, "no flash in an hour");
    const double flashTime = found->time;
    const View down = lookAt(glm::vec3(0, 50.0f, 0), glm::vec3(0), glm::vec3(0, 0, -1));
    const View up = lookAt(glm::vec3(0, 2.0f, 0), glm::vec3(0, 100.0f, 0), glm::vec3(0, 0, -1));
    const glm::ivec2 centre{kSize / 2, kSize / 2};
    const auto render = [&](double time, const View& view) {
        w.setTime(time);
        scene.setWeather(w);
        return sceneValue(at(renderOnce(device, *renderer, scene, view, *target), centre));
    };
    const glm::vec3 groundBefore = render(flashTime - 0.5, down);
    const std::uint32_t flashesBefore = renderer->stats().lightningFlashes;
    const glm::vec3 groundAt = render(flashTime + 0.002, down);
    const RenderStats lit = renderer->stats();
    const glm::vec3 skyBefore = render(flashTime - 0.5, up);
    const glm::vec3 skyAt = render(flashTime + 0.002, up);
    std::printf(
        "  a flash at %.0f m: ground %.3f before, %.3f at it (light %.2f, %u flash); cloud overhead %.3f, %.3f\n",
        double(glm::length(found->position)), double(groundBefore.g), double(groundAt.g), double(lit.lightning),
        lit.lightningFlashes, double(skyBefore.g), double(skyAt.g));
    CHECK(flashesBefore == 0 && lit.lightningFlashes >= 1 && lit.lightning > 0.5f, "flashes %u then %u, light %.2f",
          flashesBefore, lit.lightningFlashes, double(lit.lightning));
    CHECK(groundAt.g > groundBefore.g * 1.5f + 0.02f, "the ground at the flash %.3f, before %.3f", double(groundAt.g),
          double(groundBefore.g));
    CHECK(skyAt.g > skyBefore.g * 1.3f + 0.02f, "the cloud at the flash %.3f, before %.3f", double(skyAt.g),
          double(skyBefore.g));

    settings.lightning = false;
    renderer->setSettings(settings);
    const glm::vec3 off = render(flashTime + 0.002, down);
    CHECK(std::abs(off.g - groundBefore.g) < 0.01f && renderer->stats().lightning == 0.0f,
          "lightning off: the ground %.3f at the flash, %.3f before", double(off.g), double(groundBefore.g));

    // Look across the horizon under the same flash. Expose for the channel, so that
    // the diffuse light alone cannot turn the whole sky white.
    settings.clouds = Clouds::Volumetric;
    settings.stormSky = true;
    settings.cloudTemporal = false;
    settings.lightning = true;
    renderer->setSettings(settings);
    Environment dark = sunOnly();
    dark.exposure = 0.075f;
    scene.setEnvironment(dark);
    const View toward = lookAt({0, 2, 0}, {found->position.x, 170, found->position.y});
    const auto on = renderOnce(device, *renderer, scene, toward, *target);
    if (renderer->stats().clouds == Clouds::Volumetric) {
        settings.lightning = false;
        renderer->setSettings(settings);
        const auto unlit = renderOnce(device, *renderer, scene, toward, *target);
        REQUIRE(on.size() == kSize * kSize && unlit.size() == on.size(), "lightning captures");
        int rows = 0;
        for (std::size_t y = 0; y < kSize; ++y) {
            for (std::size_t x = 0; x < kSize; ++x) {
                const auto i = y * kSize + x;
                if (on[i].r > 223 && unlit[i].r < 100) {
                    ++rows;
                    break;
                }
            }
        }
        CHECK(rows > 10, "bright channel in %d rows", rows);
    }
}

// Rain (docs/weather.md, "Rain"): soaked ground darker where the rain reaches, dry under a roof (above the camera, so
// the camera sees the ground under it); the renderer's cover over the camera; the drops drawn only when asked; puddles
// with rings that move with the time; no rain without a weather, with the path tracer or where nothing rains.
QUENCH_TEST(renderer_rain_wets_the_open_ground) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(100.0f)));
    const MeshId roof = addMesh(scene, boxMesh(glm::vec3(25.0f, 0.2f, 40.0f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    // Over x -50 .. 0 at 20 m: the left half of the view below a camera at 10 m.
    scene.addInstance(
        {.mesh = roof, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {-25.0f, 20.0f, 0})});
    // Only the sky's ambient light: the roof casts no shadow, the halves differ only by their wetness.
    Environment e = sunOnly();
    e.skyAmbient = e.groundAmbient = glm::vec3(1.0f);
    scene.setEnvironment(e);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt(glm::vec3(2.0f, 10.0f, 0), glm::vec3(2.0f, 0, 0), glm::vec3(0, 0, -1));
    const glm::ivec2 open = pixelOf(view, glm::vec3(5.0f, 0, 0)), covered = pixelOf(view, glm::vec3(-2.0f, 0, 0));

    weather::Weather w(weather::Settings{.coverage = 0.0f, .cirrus = 0.0f, .wind = {.speed = 0.0f}});
    w.addCell({.position = {0.0f, 0.0f}, .radius = 8000.0f, .precipitation = 1.0f, .drifts = false});
    w.setTime(4000.0);
    scene.setWeather(w);
    const std::vector<Rgba8> dry = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().rain == Rain::Off && renderer->effects().rain == Rain::Off, "rain is off by default");

    settings.rain = Rain::Medium;
    renderer->setSettings(settings);
    std::vector<Rgba8> wet;
    for (int frame = 0; frame < 6; ++frame) wet = renderOnce(device, *renderer, scene, view, *target);
    const RenderStats s = renderer->stats();
    CHECK(s.rain == Rain::Medium && renderer->effects().rain == Rain::Medium, "rain drawn as %d", int(s.rain));
    CHECK(s.rainAtCamera > 0.9f, "precipitation at the camera %.3f", double(s.rainAtCamera));
    CHECK(s.rainOccluders >= 2 && s.rainStreaks > 0, "%u objects in the rain map, %u streaks", s.rainOccluders,
          s.rainStreaks);
    CHECK(s.rainCover >= 0.0f && s.rainCover < 0.1f, "cover %.3f in the open", double(s.rainCover));
    CHECK(!s.rainShafts, "no shafts without clouds");
    const float openDry = sceneValue(at(dry, open)).g, openWet = sceneValue(at(wet, open)).g;
    const float coveredDry = sceneValue(at(dry, covered)).g, coveredWet = sceneValue(at(wet, covered)).g;
    std::printf("  open ground %.3f dry, %.3f wet; under the roof %.3f dry, %.3f wet; %u streaks\n", double(openDry),
                double(openWet), double(coveredDry), double(coveredWet), s.rainStreaks);
    CHECK(openWet < openDry * 0.75f, "the open ground darkens: %.3f against %.3f", double(openWet), double(openDry));
    CHECK(std::abs(coveredWet - coveredDry) < coveredDry * 0.05f, "under the roof it stays dry: %.3f against %.3f",
          double(coveredWet), double(coveredDry));

    // Under the roof: the cover reaches 1 within a few frames (read back a frame or two later).
    View under = lookAt(glm::vec3(-20.0f, 10.0f, 0), glm::vec3(-20.0f, 0, 0), glm::vec3(0, 0, -1));
    for (int frame = 0; frame < 8; ++frame) renderOnce(device, *renderer, scene, under, *target);
    CHECK(renderer->stats().rainCover > 0.9f, "cover %.3f under the roof", double(renderer->stats().rainCover));

    // The drops only: a material the rain leaves as it is, with and without them.
    scene.setMaterial(grey, {.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f, .wetness = 0.0f});
    view = lookAt(glm::vec3(10.0f, 2.0f, 0), glm::vec3(10.0f, 2.0f, -10.0f));
    view.time = 2.0;
    const std::vector<Rgba8> drops = renderOnce(device, *renderer, scene, view, *target);
    settings.rain = Rain::Off;
    renderer->setSettings(settings);
    const std::vector<Rgba8> none = renderOnce(device, *renderer, scene, view, *target);
    int streaked = 0;
    for (std::size_t i = 0; i < drops.size(); ++i) streaked += std::abs(sum(drops[i]) - sum(none[i])) > 6 ? 1 : 0;
    std::printf("  %d of %u pixels with drops\n", streaked, kSize * kSize);
    CHECK(streaked > 10, "the streaks show: %d pixels", streaked);

    // Puddles fill the hollows and their rings move with the time.
    settings.rain = Rain::Medium;
    renderer->setSettings(settings);
    scene.setMaterial(grey, {.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f, .puddles = 1.0f});
    scene.addLight(
        {.type = LightType::Directional, .color = glm::vec3(5.0f), .direction = glm::vec3(0.3f, -1.0f, 0.2f)});
    // At 64 lines the old camera five metres away put every capillary wave below a pixel, so this assertion
    // counted the unrelated, much larger airborne streaks. Resolve the puddle normals in this close view.
    auto rippleTarget = device.createTexture({.format = gpu::TextureFormat::Rgba8Unorm,
                                              .usage = gpu::TextureUsage::ColorTarget,
                                              .width = 256,
                                              .height = 256,
                                              .name = "puddle ripple test"});
    REQUIRE(rippleTarget, "%s", rippleTarget.error().c_str());
    view = lookAt(glm::vec3(1.3f, 1.1f, -1.4f), glm::vec3(1.3f, 0, -3.4f));
    view.time = 10.0;
    const std::vector<Rgba8> rings0 = renderOnce(device, *renderer, scene, view, *rippleTarget);
    view.time = 10.3;
    const std::vector<Rgba8> rings1 = renderOnce(device, *renderer, scene, view, *rippleTarget);
    scene.setMaterial(grey, {.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
    const auto noPuddles1 = renderOnce(device, *renderer, scene, view, *rippleTarget);
    view.time = 10.0;
    const auto noPuddles0 = renderOnce(device, *renderer, scene, view, *rippleTarget);
    int moved = 0;
    for (std::size_t i = 0; i < rings0.size(); ++i) {
        const int animation = sum(rings0[i]) - sum(rings1[i]);
        moved += std::abs(animation - (sum(noPuddles0[i]) - sum(noPuddles1[i]))) > 6;
    }
    std::printf("  %d pixels change with the rings in 0.3 s\n", moved);
    CHECK(moved > 20, "the rings move: %d pixels", moved);

    // The path tracer (where the device has it) draws no rain; nor does a scene without a weather.
    settings.pathTracer = true;
    renderer->setSettings(settings);
    renderOnce(device, *renderer, scene, view, *target);
    if (renderer->effects().pathTracer)
        CHECK(renderer->effects().rain == Rain::Off && renderer->stats().rain == Rain::Off,
              "rain with the path tracer");
    settings.pathTracer = false;
    renderer->setSettings(settings);
    scene.clearWeather();
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().rain == Rain::Off, "rain without a weather: %d", int(renderer->stats().rain));
}

// A dry spell (RainRenderer::idle): with nothing falling and nothing wet around the camera the rain's occlusion map
// is cleared without drawing its casters, and the picture is the one without rain; once it rains, the casters are
// drawn again and the memory of where the rain reached starts from them (the floor under a roof stays dry at once).
QUENCH_TEST(renderer_rain_map_idle_while_dry) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.rain = Rain::Medium;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(100.0f)));
    const MeshId roof = addMesh(scene, boxMesh(glm::vec3(25.0f, 0.2f, 40.0f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance(
        {.mesh = roof, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {-25.0f, 20.0f, 0})});
    Environment e = sunOnly();
    e.skyAmbient = e.groundAmbient = glm::vec3(1.0f);
    scene.setEnvironment(e);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(2.0f, 10.0f, 0), glm::vec3(2.0f, 0, 0), glm::vec3(0, 0, -1));
    const glm::ivec2 open = pixelOf(view, glm::vec3(5.0f, 0, 0)), covered = pixelOf(view, glm::vec3(-2.0f, 0, 0));

    weather::Weather w(weather::Settings{.coverage = 0.0f, .cirrus = 0.0f, .wind = {.speed = 0.0f}});
    w.setTime(4000.0);
    scene.setWeather(w);
    std::vector<Rgba8> dry;
    for (int frame = 0; frame < 4; ++frame) dry = renderOnce(device, *renderer, scene, view, *target);
    RenderStats s = renderer->stats();
    CHECK(s.rain == Rain::Medium && s.rainAtCamera == 0.0f, "rain %d, %.3f at the camera", int(s.rain),
          double(s.rainAtCamera));
    CHECK(s.rainOccluders == 0, "%u objects drawn into the idle rain map", s.rainOccluders);
    settings.rain = Rain::Off;
    renderer->setSettings(settings);
    const std::vector<Rgba8> off = renderOnce(device, *renderer, scene, view, *target);
    int differ = 0;
    for (std::size_t i = 0; i < dry.size(); ++i) differ += std::abs(sum(dry[i]) - sum(off[i])) > 3 ? 1 : 0;
    CHECK(differ == 0, "%d pixels differ from the picture without rain", differ);

    settings.rain = Rain::Medium;
    renderer->setSettings(settings);
    for (int frame = 0; frame < 3; ++frame) renderOnce(device, *renderer, scene, view, *target);
    w.addCell({.position = {0.0f, 0.0f}, .radius = 8000.0f, .precipitation = 1.0f, .drifts = false});
    w.setTime(4000.0);
    scene.setWeather(w);
    std::vector<Rgba8> wet;
    for (int frame = 0; frame < 3; ++frame) wet = renderOnce(device, *renderer, scene, view, *target);
    s = renderer->stats();
    CHECK(s.rainOccluders >= 2, "%u objects in the rain map once it rains", s.rainOccluders);
    const float openDry = sceneValue(at(dry, open)).g, openWet = sceneValue(at(wet, open)).g;
    const float coveredDry = sceneValue(at(dry, covered)).g, coveredWet = sceneValue(at(wet, covered)).g;
    std::printf("  open ground %.3f dry, %.3f wet; under the roof %.3f dry, %.3f wet\n", double(openDry),
                double(openWet), double(coveredDry), double(coveredWet));
    CHECK(openWet < openDry * 0.75f, "the open ground darkens: %.3f against %.3f", double(openWet), double(openDry));
    CHECK(std::abs(coveredWet - coveredDry) < coveredDry * 0.05f, "under the roof it stays dry: %.3f against %.3f",
          double(coveredWet), double(coveredDry));
}

// Wetness follows where the rain has reached lately, not where it falls this frame (docs/weather.md, "Wetness and
// puddles"): ground that a roof moves over stays wet and dries with a time constant of a third of the weather's
// drying time, ground the rain never reached stays dry, and another scene does not take the first one's memory.
QUENCH_TEST(renderer_rain_wetness_remembers_the_rain) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    const MaterialDesc greyDesc{.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f};
    // Only the sky's ambient light: the roof casts no shadow, the ground differs only by its wetness.
    Environment e = sunOnly();
    e.skyAmbient = e.groundAmbient = glm::vec3(1.0f);
    // The roof covers x -50 .. 0 at 20 m where it is placed at -25, and x -40 .. 10 at -15.
    const auto roofAt = [](float x) { return glm::translate(glm::mat4(1.0f), {x, 20.0f, 0}); };
    Scene scene(device);
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(100.0f))), .material = scene.addMaterial(greyDesc)});
    const InstanceId roof = scene.addInstance({.mesh = addMesh(scene, boxMesh(glm::vec3(25.0f, 0.2f, 40.0f))),
                                               .material = scene.addMaterial(greyDesc),
                                               .transform = roofAt(-25.0f)});
    scene.setEnvironment(e);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(2.0f, 10.0f, 0), glm::vec3(2.0f, 0, 0), glm::vec3(0, 0, -1));
    const glm::ivec2 open = pixelOf(view, glm::vec3(5.0f, 0, 0)), covered = pixelOf(view, glm::vec3(-2.0f, 0, 0));
    weather::Weather w(weather::Settings{.coverage = 0.0f, .cirrus = 0.0f, .wind = {.speed = 0.0f}});
    w.addCell({.position = {0.0f, 0.0f}, .radius = 8000.0f, .precipitation = 1.0f, .drifts = false});
    w.setTime(4000.0);
    scene.setWeather(w);
    const auto frames = [&](Scene& s, int n) {
        std::vector<Rgba8> pixels;
        for (int frame = 0; frame < n; ++frame) pixels = renderOnce(device, *renderer, s, view, *target);
        return std::array<float, 2>{sceneValue(at(pixels, open)).g, sceneValue(at(pixels, covered)).g};
    };
    const std::array<float, 2> dry = frames(scene, 1);
    settings.rain = Rain::Medium;
    renderer->setSettings(settings);
    const std::array<float, 2> wet = frames(scene, 6);
    // The roof moves over the open ground: the rain no longer reaches it, and it stays as wet as it was.
    scene.setTransform(roof, roofAt(-15.0f));
    const std::array<float, 2> sheltered = frames(scene, 6);
    // The weather's drying time later (900 s by default, three of the memory's time constants) it has dried.
    w.setTime(4000.0 + double(w.settings().dryingTime));
    scene.setWeather(w);
    const std::array<float, 2> later = frames(scene, 2);
    std::printf("  open ground %.3f dry, %.3f wet, %.3f under the moved roof, %.3f after %.0f s; never reached %.3f "
                "dry, %.3f, %.3f, %.3f\n",
                double(dry[0]), double(wet[0]), double(sheltered[0]), double(later[0]), double(w.settings().dryingTime),
                double(dry[1]), double(wet[1]), double(sheltered[1]), double(later[1]));
    CHECK(wet[0] < dry[0] * 0.75f, "the open ground darkens: %.3f against %.3f", double(wet[0]), double(dry[0]));
    CHECK(std::abs(sheltered[0] - wet[0]) < wet[0] * 0.05f, "under the moved roof it stays wet: %.3f against %.3f",
          double(sheltered[0]), double(wet[0]));
    CHECK(std::abs(later[0] - dry[0]) < dry[0] * 0.08f, "and dries: %.3f against %.3f dry", double(later[0]),
          double(dry[0]));
    CHECK(std::abs(wet[1] - dry[1]) < dry[1] * 0.05f && std::abs(sheltered[1] - dry[1]) < dry[1] * 0.05f,
          "the ground the rain never reached stays dry: %.3f and %.3f against %.3f", double(wet[1]),
          double(sheltered[1]), double(dry[1]));

    // The open ground soaked again, then another scene with a roof over it from its first frame: dry there.
    scene.setTransform(roof, roofAt(-25.0f));
    const std::array<float, 2> again = frames(scene, 3);
    Scene other(device);
    other.addInstance({.mesh = addMesh(other, planeMesh(glm::vec2(100.0f))), .material = other.addMaterial(greyDesc)});
    other.addInstance({.mesh = addMesh(other, boxMesh(glm::vec3(25.0f, 0.2f, 40.0f))),
                       .material = other.addMaterial(greyDesc),
                       .transform = roofAt(-15.0f)});
    other.setEnvironment(e);
    other.setWeather(w);
    const std::array<float, 2> fresh = frames(other, 3);
    std::printf("  soaked again %.3f; under the roof of another scene %.3f\n", double(again[0]), double(fresh[0]));
    CHECK(again[0] < dry[0] * 0.75f, "soaked again: %.3f against %.3f", double(again[0]), double(dry[0]));
    CHECK(std::abs(fresh[0] - dry[0]) < dry[0] * 0.05f, "another scene's roof keeps it dry: %.3f against %.3f",
          double(fresh[0]), double(dry[0]));
}

// A slatted roof entirely above the view can only remove bright streaks from the black sky below. Interpolating
// the rain map's depths across the slats and open gaps instead creates bright splash crowns in that empty sky.
QUENCH_TEST(renderer_rain_splashes_land_on_surfaces) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.rain = Rain::High;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment env = sunOnly();
    env.skyAmbient = env.groundAmbient = glm::vec3(0.6f);
    scene.setEnvironment(env);
    const MeshId slat = addMesh(scene, boxMesh({8.0f, 0.05f, 0.18f}));
    const MaterialId mat = scene.addMaterial({});
    const MeshId floor = addMesh(scene, planeMesh(glm::vec2(8.0f, 5.5f)));
    scene.addInstance({.mesh = floor, .material = mat, .transform = glm::translate(glm::mat4(1), {0, -7, -5})});
    std::array<InstanceId, 12> roof;
    for (std::size_t i = 0; i < roof.size(); ++i)
        roof[i] = scene.addInstance(
            {.mesh = slat, .material = mat, .transform = glm::translate(glm::mat4(1), {0.0f, 8.0f, -1.0f - 0.8f * i})});
    weather::Weather weather(weather::Settings{.coverage = 0.0f, .cirrus = 0.0f, .wind = {.speed = 0.0f}});
    weather.addCell({.radius = 8000.0f, .precipitation = 1.0f, .drifts = false});
    weather.setTime(4000.0);
    scene.setWeather(weather);
    constexpr std::uint32_t size = 192;
    auto target = device.createTexture({.format = gpu::TextureFormat::Rgba8Unorm,
                                        .usage = gpu::TextureUsage::ColorTarget,
                                        .width = size,
                                        .height = size,
                                        .name = "rain contact test"});
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt({0, 1, 0}, {0, 1, -10});
    int brightened = 0, sheltered = 0;
    for (int frame = 0; frame < 8; ++frame) {
        view.time = 4.0 + frame * 0.15;
        for (InstanceId id : roof) scene.setCastsShadows(id, false);
        const auto open = renderOnce(device, *renderer, scene, view, *target);
        for (InstanceId id : roof) scene.setCastsShadows(id, true);
        const auto covered = renderOnce(device, *renderer, scene, view, *target);
        REQUIRE(open.size() == size * size && open.size() == covered.size(), "read both frames");
        for (std::size_t i = 0; i < open.size(); ++i) {
            const int change = sum(covered[i]) - sum(open[i]);
            brightened += change > 6;
            sheltered += change < -6;
        }
    }
    std::printf("  %d pixels sheltered, %d brighter below the roof\n", sheltered, brightened);
    CHECK(sheltered > 0, "the overhead slats blocked rain at %d pixels", sheltered);
    CHECK(brightened == 0, "%d newly bright pixels in empty space below the slats", brightened);
}

// Two pieces of paving under the same sky. An impact transmits and displaces the pale surface under it, while the
// film and ejecta return sky light from the dark tile. Toggle only the rain-map contact at the same instant.
QUENCH_TEST(renderer_rain_impacts_follow_the_surface_light) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.rain = Rain::High;
    settings.rainShafts = false;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment env = sunOnly();
    env.skyAmbient = env.groundAmbient = glm::vec3(0.55f);
    scene.setEnvironment(env);
    const MeshId tile = addMesh(scene, planeMesh({6, 8}));
    std::array<InstanceId, 2> floor;
    for (std::size_t i = 0; i < floor.size(); ++i) {
        // Emission fixes the two reference radiances through both renders, independently of the wetness shader.
        const auto mat = scene.addMaterial(
            {.baseColor = glm::vec4(0, 0, 0, 1), .emissive = glm::vec3(i == 0 ? 0.5f : 0.025f), .wetness = 0.0f});
        floor[i] = scene.addInstance(
            {.mesh = tile, .material = mat, .transform = glm::translate(glm::mat4(1), {i == 0 ? -6 : 6, 0, 0})});
    }
    weather::Weather weather(weather::Settings{.coverage = 0.0f, .cirrus = 0.0f, .wind = {.speed = 0.0f}});
    weather.addCell({.radius = 8000.0f, .precipitation = 1.0f, .drifts = false});
    weather.setTime(4000.0);
    scene.setWeather(weather);
    constexpr std::uint32_t size = 192;
    auto target = device.createTexture({.format = gpu::TextureFormat::Rgba8Unorm,
                                        .usage = gpu::TextureUsage::ColorTarget,
                                        .width = size,
                                        .height = size,
                                        .name = "rain on pale and dark paving"});
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt({0, 1.0f, 1.8f}, {0, 0, 0});
    int darkerOnPale = 0, brighterOnDark = 0;
    for (int frame = 0; frame < 10; ++frame) {
        view.time = 2.1 + 0.075 * frame;
        for (InstanceId id : floor) scene.setCastsShadows(id, false);
        const auto air = renderOnce(device, *renderer, scene, view, *target);
        for (InstanceId id : floor) scene.setCastsShadows(id, true);
        const auto hits = renderOnce(device, *renderer, scene, view, *target);
        REQUIRE(air.size() == size * size && hits.size() == air.size(), "read both frames");
        for (std::size_t i = 0; i < air.size(); ++i) {
            const int change = sum(hits[i]) - sum(air[i]);
            const auto x = i % size;
            darkerOnPale += x < size / 2 - 2 && change < -6;
            brighterOnDark += x > size / 2 + 2 && change > 6;
        }
    }
    std::printf("  impacts darken %d pixels on pale paving and brighten %d on dark paving\n", darkerOnPale,
                brighterOnDark);
    CHECK(darkerOnPale > 5 && brighterOnDark > 5, "impacts pick up the ground and sky on both finishes");
}

// A drop is clear water: in the dark it draws no dark line over a light behind it (a streak takes from what is
// behind it at most as much light as it sends itself), while by day it still shows against a wall.
QUENCH_TEST(renderer_rain_takes_little_from_a_light) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.rain = Rain::High;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(100.0f)));
    const MeshId wallMesh = addMesh(scene, boxMesh(glm::vec3(30.0f, 30.0f, 0.2f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
    // A wall that glows, 8 m in front of the camera, filling the view; the rain leaves its surface as it is.
    const MaterialId glowing = scene.addMaterial({.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f),
                                                  .emissive = glm::vec3(0.1f, 0.6f, 0.45f),
                                                  .roughness = 0.9f,
                                                  .wetness = 0.0f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance(
        {.mesh = wallMesh, .material = glowing, .transform = glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -8.0f})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    weather::Weather w(weather::Settings{.coverage = 0.0f, .cirrus = 0.0f, .wind = {.speed = 0.0f}});
    w.addCell({.position = {0.0f, 0.0f}, .radius = 8000.0f, .precipitation = 1.0f, .drifts = false});
    w.setTime(4000.0);
    scene.setWeather(w);
    View view = lookAt(glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.0f, 2.0f, -8.0f));
    view.time = 2.0;

    // How many pixels the drops change, how many of those they darken by more than a tenth, and the most they take.
    struct Drops {
        int changed = 0, darker = 0;
        float most = 0.0f;
    };
    const auto drops = [&](glm::vec3 ambient) {
        Environment e = sunOnly();
        e.skyAmbient = e.groundAmbient = ambient;
        scene.setEnvironment(e);
        settings.rain = Rain::High;
        renderer->setSettings(settings);
        std::vector<Rgba8> with;
        for (int frame = 0; frame < 4; ++frame) with = renderOnce(device, *renderer, scene, view, *target);
        const std::uint32_t streaks = renderer->stats().rainStreaks;
        settings.rain = Rain::Off;
        renderer->setSettings(settings);
        const std::vector<Rgba8> without = renderOnce(device, *renderer, scene, view, *target);
        Drops d;
        for (std::size_t i = 0; i < with.size(); ++i) {
            const float a = sceneValue(with[i]).g, b = sceneValue(without[i]).g;
            if (std::abs(sum(with[i]) - sum(without[i])) > 6) ++d.changed;
            if (b > 0.2f && a < 0.9f * b) ++d.darker;
            if (b > 0.2f) d.most = std::max(d.most, (b - a) / b);
        }
        CHECK(streaks > 0, "streaks drawn");
        return d;
    };
    const Drops night = drops(glm::vec3(0.0f));
    const Drops day = drops(glm::vec3(1.0f));
    std::printf("  at night %d pixels change, %d darker by a tenth, the most taken %.3f; by day %d change, %d darker, "
                "%.3f\n",
                night.changed, night.darker, double(night.most), day.changed, day.darker, double(day.most));
    CHECK(night.darker == 0 && night.most < 0.05f, "no dark lines over the light: %d pixels, the most %.3f",
          night.darker, double(night.most));
    CHECK(day.changed > 10, "by day the streaks show against the wall: %d pixels", day.changed);
}

// At night rain and snow show where a lamp's light falls through them, in the lamp's colour, and not without it:
// the frame's point and spot lights light the drops and the flakes.
QUENCH_TEST(renderer_rain_and_snow_show_in_a_lamps_light) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    // A black night over a black ground; a red lamp 3 m up, 5 m in front of the camera, which looks level at it.
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(100.0f)));
    scene.addInstance(
        {.mesh = ground,
         .material = scene.addMaterial({.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), .roughness = 1.0f})});
    scene.setEnvironment(sunOnly());
    const LightDesc lamp{.type = LightType::Point,
                         .color = glm::vec3(1.0f, 0.1f, 0.05f),
                         .intensity = 30.0f,
                         .position = {0.0f, 3.0f, -5.0f},
                         .range = 14.0f};
    const LightId light = scene.addLight(lamp);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt(glm::vec3(0.0f, 2.5f, 0.0f), glm::vec3(0.0f, 2.5f, -5.0f));
    view.time = 2.0;

    // The air's pixels (the upper half of the picture, over the horizon) that are lit, and their red and green.
    struct Lit {
        int pixels = 0;
        double red = 0.0, green = 0.0;
    };
    const auto air = [&](bool lampOn) {
        LightDesc d = lamp;
        if (!lampOn) d.intensity = 0.0f;
        scene.setLight(light, d);
        std::vector<Rgba8> image;
        for (int frame = 0; frame < 4; ++frame) image = renderOnce(device, *renderer, scene, view, *target);
        Lit lit;
        const int size = int(kSize);
        for (int y = 0; y < size / 2 - 4; ++y) {
            for (int x = 0; x < size; ++x) {
                const glm::vec3 v = sceneValue(at(image, {x, y}));
                if (v.r < 0.004f) continue;
                ++lit.pixels;
                lit.red += double(v.r);
                lit.green += double(v.g);
            }
        }
        return lit;
    };
    const auto falls = [&](float temperature, Rain rain, Snow snow, const char* what) {
        weather::Weather w(
            weather::Settings{.coverage = 0.0f, .cirrus = 0.0f, .wind = {.speed = 0.0f}, .temperature = temperature});
        w.addCell({.position = {0.0f, 0.0f}, .radius = 8000.0f, .precipitation = 1.0f, .drifts = false});
        w.setTime(4000.0);
        scene.setWeather(w);
        settings.rain = Rain::Off;
        settings.snow = Snow::Off;
        renderer->setSettings(settings);
        const Lit dry = air(true);
        settings.rain = rain;
        settings.snow = snow;
        renderer->setSettings(settings);
        const Lit dark = air(false);
        const Lit lit = air(true);
        const RenderStats s = renderer->stats();
        std::printf("  %s: %d lit pixels of the air with the lamp (red %.2f, green %.2f), %d without it, %d with "
                    "the lamp and nothing falling\n",
                    what, lit.pixels, lit.red, lit.green, dark.pixels, dry.pixels);
        CHECK(s.rainStreaks + s.snowFlakes > 0, "%s drawn", what);
        CHECK(dry.pixels == 0 && dark.pixels == 0, "%s: the air is dark without the lamp or the fall: %d, %d", what,
              dry.pixels, dark.pixels);
        CHECK(lit.pixels > 40, "%s shows in the lamp's light: %d pixels", what, lit.pixels);
        CHECK(lit.red > 4.0 * lit.green, "%s in the lamp's colour: red %.2f, green %.2f", what, lit.red, lit.green);
    };
    falls(10.0f, Rain::High, Snow::Off, "rain");
    falls(-5.0f, Rain::Off, Snow::High, "snow");
}

// Rain shafts and the rainbow need the clouds (their weather map): drawn under a raining cell seen from afar.
QUENCH_TEST(renderer_rain_shafts_from_afar) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.rain = Rain::Medium;
    settings.rainbow = true;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(20000.0f)));
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(0.3f, 0.3f, 0.3f, 1.0f)})});
    addSun(scene, glm::normalize(glm::vec3(0.0f, -0.4f, -1.0f)));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    weather::Weather w(weather::Settings{.coverage = 0.0f, .cirrus = 0.0f, .wind = {.speed = 0.0f}});
    w.addCell({.position = {0.0f, -6000.0f}, .radius = 3000.0f, .precipitation = 1.0f, .drifts = false});
    scene.setWeather(w);
    const View view = lookAt(glm::vec3(0, 50.0f, 0), glm::vec3(0, 400.0f, -6000.0f));

    renderOnce(device, *renderer, scene, view, *target);
    CHECK(!renderer->stats().rainShafts && renderer->effects().rainShafts == false, "no shafts without clouds");
    settings.clouds = Clouds::Volumetric;
    renderer->setSettings(settings);
    const std::vector<Rgba8> with = renderOnce(device, *renderer, scene, view, *target);
    const RenderStats s = renderer->stats();
    CHECK(s.rainShafts && s.rainbow, "shafts %d, rainbow %d", int(s.rainShafts), int(s.rainbow));
    CHECK(s.rainAtCamera == 0.0f, "no rain at the camera: %.3f", double(s.rainAtCamera));
    settings.rainShaftDensity = 0.1f;
    renderer->setSettings(settings);
    const auto thin = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().rainShafts, "thin shafts still drawn");
    settings.rainShafts = false;
    renderer->setSettings(settings);
    const std::vector<Rgba8> without = renderOnce(device, *renderer, scene, view, *target);
    CHECK(!renderer->stats().rainShafts, "shafts off");
    int veiled = 0;
    for (std::size_t i = 0; i < with.size(); ++i) veiled += std::abs(sum(with[i]) - sum(without[i])) > 6 ? 1 : 0;
    std::printf("  %d of %u pixels veiled by the shaft\n", veiled, kSize * kSize);
    CHECK(veiled > 20, "the shaft shows: %d pixels", veiled);
    int fullDelta = 0, thinDelta = 0;
    for (std::size_t i = 0; i < with.size(); ++i) {
        fullDelta += std::abs(sum(with[i]) - sum(without[i]));
        thinDelta += std::abs(sum(thin[i]) - sum(without[i]));
    }
    CHECK(thinDelta > 0 && thinDelta < fullDelta, "thinner shafts: %d vs %d", thinDelta, fullDelta);

    const View above = lookAt(glm::vec3(0, 10000.f, 0), glm::vec3(0, 0, -6000.f));
    renderOnce(device, *renderer, scene, above, *target);
    CHECK(renderer->stats().cloudsOverScene, "clouds in front of ground by default");
    settings.cloudsOverScene = false;
    renderer->setSettings(settings);
    renderOnce(device, *renderer, scene, above, *target);
    CHECK(!renderer->stats().cloudsOverScene && renderer->stats().clouds == Clouds::Volumetric,
          "clear tactical view retains the volumetric sky");
}

// Snow (docs/weather.md, "Snow"): the weather's snow cover whitens the open ground, not the ground under a roof nor a
// material without snow; the flakes drawn only when asked; snow is not drawn as rain; its shafts from afar are drawn
// only with the snow on, and veil more than the rain's.
QUENCH_TEST(renderer_snow_covers_the_open_ground) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(100.0f)));
    const MeshId roof = addMesh(scene, boxMesh(glm::vec3(25.0f, 0.2f, 40.0f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.3f, 0.3f, 0.3f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance(
        {.mesh = roof, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {-25.0f, 20.0f, 0})});
    Environment e = sunOnly();
    e.skyAmbient = e.groundAmbient = glm::vec3(1.0f);
    scene.setEnvironment(e);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt(glm::vec3(2.0f, 10.0f, 0), glm::vec3(2.0f, 0, 0), glm::vec3(0, 0, -1));
    const glm::ivec2 open = pixelOf(view, glm::vec3(5.0f, 0, 0)), covered = pixelOf(view, glm::vec3(-2.0f, 0, 0));

    weather::Weather w(
        weather::Settings{.coverage = 0.0f, .cirrus = 0.0f, .wind = {.speed = 0.0f}, .temperature = -3.0f});
    w.addCell({.position = {0.0f, 0.0f}, .radius = 8000.0f, .precipitation = 1.0f, .drifts = false});
    w.setTime(4000.0);
    scene.setWeather(w);
    const std::vector<Rgba8> bare = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().snow == Snow::Off && renderer->effects().snow == Snow::Off, "snow is off by default");

    settings.snow = Snow::Medium;
    renderer->setSettings(settings);
    std::vector<Rgba8> white;
    for (int frame = 0; frame < 6; ++frame) white = renderOnce(device, *renderer, scene, view, *target);
    const RenderStats s = renderer->stats();
    CHECK(s.snow == Snow::Medium && renderer->effects().snow == Snow::Medium, "snow drawn as %d", int(s.snow));
    CHECK(s.snowAtCamera > 0.9f && s.snowShareAtCamera == 1.0f && s.rainAtCamera == 0.0f,
          "snowfall %.3f (share %.3f), rain %.3f at the camera", double(s.snowAtCamera), double(s.snowShareAtCamera),
          double(s.rainAtCamera));
    CHECK(s.rain == Rain::Off && s.rainOccluders >= 2 && s.snowFlakes > 0, "rain %d, %u objects in the map, %u flakes",
          int(s.rain), s.rainOccluders, s.snowFlakes);
    const float openBare = sceneValue(at(bare, open)).g, openWhite = sceneValue(at(white, open)).g;
    const float coveredBare = sceneValue(at(bare, covered)).g, coveredWhite = sceneValue(at(white, covered)).g;
    std::printf("  open ground %.3f bare, %.3f under snow; under the roof %.3f bare, %.3f\n", double(openBare),
                double(openWhite), double(coveredBare), double(coveredWhite));
    CHECK(openWhite > openBare * 1.8f, "the open ground whitens: %.3f against %.3f", double(openWhite),
          double(openBare));
    CHECK(std::abs(coveredWhite - coveredBare) < coveredBare * 0.05f, "under the roof it stays bare: %.3f against %.3f",
          double(coveredWhite), double(coveredBare));

    // The ground is inside the rain map in XY but beyond its far plane. A cleared texel
    // must not act as a roof when an overhead camera rises out of range.
    const View high = lookAt(glm::vec3(12, 160, 0), glm::vec3(12, 0, 0), glm::vec3(0, 0, -1));
    const auto overhead = renderOnce(device, *renderer, scene, high, *target);
    const float highWhite = sceneValue(at(overhead, pixelOf(high, glm::vec3(12, 0, 0)))).g;
    CHECK(highWhite > openBare * 1.8f, "open beyond the map depth: %.3f vs %.3f", double(highWhite), double(openBare));

    scene.setMaterial(grey, {.baseColor = glm::vec4(0.3f, 0.3f, 0.3f, 1.0f), .roughness = 0.9f, .snow = 0.0f});
    const std::vector<Rgba8> optedOut = renderOnce(device, *renderer, scene, view, *target);
    const float openOut = sceneValue(at(optedOut, open)).g;
    CHECK(std::abs(openOut - openBare) < openBare * 0.05f, "snow on a material without it: %.3f against %.3f",
          double(openOut), double(openBare));

    // The flakes only (the ground keeps no snow), with and without them; with the rain on too, no streaks fall.
    view = lookAt(glm::vec3(10.0f, 2.0f, 0), glm::vec3(10.0f, 2.0f, -10.0f));
    view.time = 2.0;
    const std::vector<Rgba8> flakes = renderOnce(device, *renderer, scene, view, *target);
    settings.snow = Snow::Off;
    renderer->setSettings(settings);
    const std::vector<Rgba8> none = renderOnce(device, *renderer, scene, view, *target);
    int flaked = 0;
    for (std::size_t i = 0; i < flakes.size(); ++i) flaked += std::abs(sum(flakes[i]) - sum(none[i])) > 6 ? 1 : 0;
    std::printf("  %d of %u pixels with flakes\n", flaked, kSize * kSize);
    CHECK(flaked > 10, "the flakes show: %d pixels", flaked);
    settings.rain = Rain::Medium;
    renderer->setSettings(settings);
    const std::vector<Rgba8> asRain = renderOnce(device, *renderer, scene, view, *target);
    int streaked = 0;
    for (std::size_t i = 0; i < asRain.size(); ++i) streaked += std::abs(sum(asRain[i]) - sum(none[i])) > 6 ? 1 : 0;
    CHECK(streaked == 0, "snow drawn as rain: %d pixels", streaked);
}

// The snow's shafts from afar (with clouds): denser than the rain's under the same cell, and not drawn as rain.
QUENCH_TEST(renderer_snow_shafts_from_afar) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.clouds = Clouds::Volumetric;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(20000.0f)));
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(0.3f, 0.3f, 0.3f, 1.0f)})});
    addSun(scene, glm::normalize(glm::vec3(0.0f, -0.4f, -1.0f)));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    weather::Settings ws{.coverage = 0.0f, .cirrus = 0.0f, .wind = {.speed = 0.0f}};
    weather::Weather w(ws);
    w.addCell({.position = {0.0f, -6000.0f}, .radius = 3000.0f, .precipitation = 0.5f, .drifts = false});
    scene.setWeather(w);
    const View view = lookAt(glm::vec3(0, 50.0f, 0), glm::vec3(0, 400.0f, -6000.0f));
    const auto veil = [&](Rain rain, Snow snow, float temperature) {
        ws.temperature = temperature;
        w.setSettings(ws);
        scene.setWeather(w);
        settings.rain = rain;
        settings.snow = snow;
        settings.rainShafts = false;
        renderer->setSettings(settings);
        const std::vector<Rgba8> without = renderOnce(device, *renderer, scene, view, *target);
        settings.rainShafts = true;
        renderer->setSettings(settings);
        const std::vector<Rgba8> with = renderOnce(device, *renderer, scene, view, *target);
        // Under the clouds only: they shimmer a little from frame to frame.
        constexpr std::size_t first = 24 * kSize;
        double change = 0.0;
        for (std::size_t i = first; i < with.size(); ++i) change += std::abs(sum(with[i]) - sum(without[i]));
        return change / double(with.size() - first);
    };
    const double rain = veil(Rain::Medium, Snow::Off, 15.0f);
    const double snow = veil(Rain::Off, Snow::Medium, -5.0f);
    const double hidden = veil(Rain::Medium, Snow::Off, -5.0f);
    std::printf("  mean change by the shaft: rain %.3f, snow %.3f, snow with only the rain drawn %.3f\n", rain, snow,
                hidden);
    CHECK(renderer->stats().snowAtCamera == 0.0f, "snow at the camera: %.3f", double(renderer->stats().snowAtCamera));
    CHECK(snow > rain * 1.5, "the snow's shaft %.3f against the rain's %.3f", snow, rain);
    CHECK(hidden < rain * 0.1, "snow drawn as rain from afar: %.3f", hidden);
}

// Slats whose spacing nears a pixel: the jitter puts a whole patch on the slats in one frame and into the gaps in the
// next. RenderSettings::flickerFilter holds the patch near its mean, leaves an edge as it is and follows a change of
// light that goes one way.
QUENCH_TEST(renderer_flicker_filter) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.antiAliasing = AntiAliasing::Taa;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().antiAliasing != AntiAliasing::Taa) QUENCH_SKIP("no TAA on this device");
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    Environment dark = sunOnly();
    dark.fogColor = glm::vec3(0.f);
    scene.setEnvironment(dark);
    const View view = lookAt(glm::vec3(0, 0, 4), glm::vec3(0));
    const float pixel = 8.f * std::tan(view.fovY * 0.5f) / float(kSize);
    const MaterialId lit = scene.addMaterial({.emissive = glm::vec3(0.5f)});
    const MaterialId sheet = scene.addMaterial({.emissive = glm::vec3(0.5f)});
    const MeshId slat = addMesh(scene, boxMesh({10.f * pixel, 0.25f * pixel, 0.001f}));
    for (int i = -10; i < 10; ++i)
        scene.addInstance(
            {.mesh = slat,
             .material = lit,
             .transform = glm::translate(glm::mat4(1.f), {-14.f * pixel, (float(i) + 0.5f) * pixel, 0.f})});
    scene.addInstance({.mesh = addMesh(scene, boxMesh({8.f * pixel, 8.f * pixel, 0.001f})),
                       .material = sheet,
                       .transform = glm::translate(glm::mat4(1.f), {14.f * pixel, 0.f, 0.f})});
    constexpr int mid = int(kSize / 2);
    struct Seen {
        int swing;                 // how far the middle of the slats goes up and down over two cycles of the jitter
        int plate, inside, beside; // the plate's middle, 2 pixels inside its edge and 2 beside it
    };
    const auto look = [&](float strength) {
        settings.flickerFilter = strength;
        renderer->setSettings(settings);
        int lo = 255, hi = 0;
        std::vector<Rgba8> frame;
        for (int i = 0; i < 48; ++i) {
            frame = renderOnce(device, *renderer, scene, view, *target);
            if (i < 32) continue;
            const int value = at(frame, {mid - 14, mid}).r;
            lo = std::min(lo, value);
            hi = std::max(hi, value);
        }
        return Seen{hi - lo, at(frame, {mid + 14, mid}).r, at(frame, {mid + 8, mid}).r, at(frame, {mid + 4, mid}).r};
    };
    const Seen off = look(0.f), on = look(1.f);
    std::printf("slats swing by %d, filtered by %d\n", off.swing, on.swing);
    CHECK(off.swing > 60, "the slats flash without the filter: %d", off.swing);
    CHECK(on.swing * 3 < off.swing, "the filter calms them: %d from %d", on.swing, off.swing);
    CHECK(std::abs(on.plate - off.plate) <= 1 && std::abs(on.inside - off.inside) <= 2 &&
              std::abs(on.beside - off.beside) <= 2,
          "an edge stays: %d %d %d from %d %d %d", on.plate, on.inside, on.beside, off.plate, off.inside, off.beside);
    // The plate goes dark at once: what stays must be TAA's own trail.
    scene.setMaterial(sheet, {.emissive = glm::vec3(0.1f)});
    std::vector<Rgba8> after;
    for (int i = 0; i < 3; ++i) after = renderOnce(device, *renderer, scene, view, *target);
    const int filtered = at(after, {mid + 14, mid}).r;
    scene.setMaterial(sheet, {.emissive = glm::vec3(0.5f)});
    look(0.f);
    scene.setMaterial(sheet, {.emissive = glm::vec3(0.1f)});
    for (int i = 0; i < 3; ++i) after = renderOnce(device, *renderer, scene, view, *target);
    CHECK(std::abs(filtered - at(after, {mid + 14, mid}).r) <= 2, "a change of light is not held back: %d, plain %d",
          filtered, at(after, {mid + 14, mid}).r);
}

// As the camera slides sideways the bright masthead fitting briefly covers the distant blue surface.
// An exposed patch should immediately have the same colour as the rest of the background.
QUENCH_TEST(renderer_flicker_filter_reveals_background) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings();
    settings.antiAliasing = AntiAliasing::Taa;
    auto renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().antiAliasing != AntiAliasing::Taa) QUENCH_SKIP("no TAA on this device");
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const View view = lookAt(glm::vec3(0, 0, 4), glm::vec3(0));
    const float pixel = 8.f * std::tan(view.fovY * .5f) / float(kSize);
    const auto backdrop = scene.addMaterial({.baseColor = glm::vec4(0, 0, 0, 1), .emissive = {.04f, .14f, .26f}});
    const auto plane = scene.addInstance({.mesh = addMesh(scene, boxMesh({40.f, 40.f, .01f})), .material = backdrop});
    scene.addInstance({.mesh = addMesh(scene, boxMesh({3.f * pixel, 2.5f * pixel, .001f})),
                       .material = scene.addMaterial({.emissive = glm::vec3(1.f)})});
    const auto cap = scene.addMaterial({.baseColor = glm::vec4(0, 0, 0, 1)});
    for (float y : {-3.5f, 3.5f})
        scene.addInstance({.mesh = addMesh(scene, boxMesh({3.5f * pixel, pixel, .001f})),
                           .material = cap,
                           .transform = glm::translate(glm::mat4(1), {0.f, y * pixel, 0.f})});
    constexpr int mid = int(kSize / 2);
    const auto trail = [&](float strength, float gap, int side) {
        const glm::mat4 start = glm::translate(glm::mat4(1), {0.f, 0.f, -gap});
        scene.setTransform(plane, start, true);
        settings.flickerFilter = strength;
        renderer->setSettings(settings);
        std::vector<Rgba8> frame;
        // Keep both passes on the same phases of the eight-frame jitter.
        for (int i = 0; i < 18; ++i) frame = renderOnce(device, *renderer, scene, view, *target);
        const int reference = at(frame, {mid - 12, mid}).r;
        int peak = 0;
        for (int i = 1; i <= 6; ++i) {
            const float dx = float(i) * 4.65f;
            const glm::vec3 offset(-float(side) * dx * pixel, 0.f, 0.f);
            // Give the near surface the same screen motion as the distant plane at 20 m.
            // At the waterline the surfaces slide past one another at almost the same depth.
            const float follow = 1.f - (4.f + gap) / 20.f;
            if (follow > 0.f) scene.setTransform(plane, glm::translate(start, offset * follow));
            frame = renderOnce(device, *renderer, scene, lookAt(offset + glm::vec3(0, 0, 4), offset), *target);
            for (int x = -3; x <= int(dx) - 7; ++x) {
                const int column = side > 0 ? mid + x : mid - 1 - x;
                for (int y = -5; y <= 5; ++y)
                    peak = std::max(peak, std::abs(int(at(frame, {column, mid + y}).r) - reference));
            }
        }
        return peak;
    };
    const int off = trail(0.f, 16.f, 1), on = trail(1.f, 16.f, 1);
    std::printf("uncovered background: peak red error %d, filtered %d\n", off, on);
    CHECK(on <= off + 3, "a passing light leaves the background clear: %d from %d", on, off);
    for (int side : {-1, 1}) {
        const int plain = trail(0.f, .08f, side), filtered = trail(1.f, .08f, side);
        std::printf("near surface (%d): peak red error %d, filtered %d\n", side, plain, filtered);
        CHECK(filtered <= plain + 3, "no trail at similar depth (%d): %d from %d", side, filtered, plain);
    }
}

// A one-pixel rail straddles two columns. Jitter moves its coverage between them. Measure both the
// variation over one full cycle and the contrast with the adjacent background after convergence.
QUENCH_TEST(renderer_taa_still_rail) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.antiAliasing = AntiAliasing::Taa;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().antiAliasing != AntiAliasing::Taa) QUENCH_SKIP("no TAA on this device");
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    Environment dark = sunOnly();
    dark.fogColor = glm::vec3(0.f); // Keep the horizon black below the rail too.
    scene.setEnvironment(dark);
    View view = lookAt(glm::vec3(0, 0, 4), glm::vec3(0));
    const float pixel = 8.f * std::tan(view.fovY * 0.5f) / float(kSize);
    const MeshId rail = addMesh(scene, boxMesh({0.52f * pixel, 1.f, 0.001f}));
    const MaterialId lit = scene.addMaterial({.emissive = glm::vec3(0.5f)});
    const InstanceId post = scene.addInstance({.mesh = rail, .material = lit});
    constexpr int mid = int(kSize / 2);
    int lo = 255, hi = 0;
    for (int i = 0; i < 40; ++i) {
        const auto frame = renderOnce(device, *renderer, scene, view, *target);
        if (i < 32) continue;
        const int value = at(frame, {mid, mid}).r;
        lo = std::min(lo, value);
        hi = std::max(hi, value);
        CHECK(at(frame, {mid + 1, mid}).r < 5, "crisp edge at frame %d: %d", i, at(frame, {mid + 1, mid}).r);
    }
    CHECK(lo > 80 && hi - lo < 12, "still rail brightness %d..%d", lo, hi);
    scene.setTransform(post, glm::translate(glm::mat4(1.f), {8.f * pixel, 0.f, 0.f}));
    const auto moved = renderOnce(device, *renderer, scene, view, *target);
    CHECK(at(moved, {mid, mid}).r < 5, "no trail on the uncovered background: %d", at(moved, {mid, mid}).r);
    CHECK(at(moved, {mid + 8, mid}).r > 80, "object velocity follows the rail with a still camera");
    const glm::vec3 pan(4.f * pixel, 0.f, 0.f);
    const View shifted = lookAt(glm::vec3(0, 0, 4) + pan, pan);
    const auto panned = renderOnce(device, *renderer, scene, shifted, *target);
    CHECK(at(panned, {mid + 4, mid}).r > 80, "camera velocity follows the stationary rail");
    view.cut = true;
    const auto cut = renderOnce(device, *renderer, scene, view, *target);
    CHECK(at(cut, {mid + 8, mid}).r > 160, "cut starts from current coverage");
}

QUENCH_TEST(renderer_taa_motion_vectors_and_render_scale) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.antiAliasing = AntiAliasing::Taa;
    settings.bloom = true;
    settings.renderScale = 0.5f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    CHECK(renderer->effects().antiAliasing == AntiAliasing::Taa, "TAA available on %s", device.caps().driver.c_str());
    Scene scene(device);
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.4f)));
    const MaterialId white = scene.addMaterial({});
    const InstanceId moving = scene.addInstance({.mesh = box, .material = white});
    addSun(scene, glm::vec3(-0.3f, -1.0f, -0.5f));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 1, 4), glm::vec3(0));
    std::vector<Rgba8> pixels;
    for (int frame = 0; frame < 4; ++frame) {
        scene.setTransform(moving, glm::translate(glm::mat4(1.0f), glm::vec3(0.1f * float(frame), 0, 0)));
        pixels = renderOnce(device, *renderer, scene, view, *target);
        if (frame > 0)
            CHECK(renderer->stats().movedInstances == 1, "frame %d: %u moved", frame, renderer->stats().movedInstances);
    }
    CHECK(renderer->stats().renderWidth == kSize / 2, "render width %u", renderer->stats().renderWidth);
    scene.setTransform(moving, glm::translate(glm::mat4(1.0f), glm::vec3(0.3f, 0, 0)), true);
    pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().movedInstances == 0, "a teleport has no motion");
    scene.setTransform(moving, glm::translate(glm::mat4(1.0f), glm::vec3(0.30001f, 0, 0)));
    pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().movedInstances == 0, "a hundredth of a millimetre is no motion on the screen");
    const Rgba8 c = at(pixels, pixelOf(view, glm::vec3(0.3f, 0.4f, 0.0f)));
    CHECK(sum(c) > 150, "the box is drawn: %d %d %d", c.r, c.g, c.b);
}

// A moving cut-out panel takes the motion vector pass without a depth target (velocity_cutout_fs): its solid half is
// drawn, and the ground stays visible through its holes.
QUENCH_TEST(renderer_moving_cutout_motion_vectors) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.antiAliasing = AntiAliasing::Taa;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId panel = addMesh(scene, planeMesh(glm::vec2(1.0f)));
    const std::vector<std::byte> cut = halfCutPixels();
    Result<TextureId> texture = scene.addTexture({.width = 16, .height = 16, .pixels = cut, .mipmaps = false});
    REQUIRE(texture, "%s", texture.error().c_str());
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(0.1f, 0.1f, 0.6f, 1.0f)})});
    MaterialDesc fence{.baseColor = glm::vec4(0.8f, 0.05f, 0.05f, 1.0f), .alphaCutoff = 0.5f};
    fence.textures[0] = *texture;
    const InstanceId moving =
        scene.addInstance({.mesh = panel, .material = scene.addMaterial(fence), .transform = kPanelPlace});
    scene.setEnvironment(sunOnly());
    scene.addLight({.type = LightType::Directional, .color = glm::vec3(1.0f), .direction = glm::vec3(0, -1, 0)});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    std::vector<Rgba8> pixels;
    float x = 0.0f;
    for (int frame = 0; frame < 6; ++frame) {
        x = 0.1f * float(frame);
        scene.setTransform(moving, glm::translate(kPanelPlace, {x, 0, 0}));
        pixels = renderOnce(device, *renderer, scene, kTopView, *target);
        if (frame > 0)
            CHECK(renderer->stats().movedInstances == 1, "frame %d: %u moved", frame, renderer->stats().movedInstances);
    }
    const Rgba8 solid = at(pixels, pixelOf(kTopView, {x + 0.5f, 2.0f, 0.3f}));
    const Rgba8 hole = at(pixels, pixelOf(kTopView, {x - 0.5f, 2.0f, 0.3f}));
    CHECK(solid.r > 2 * solid.b, "the solid half is drawn: %d %d %d", solid.r, solid.g, solid.b);
    CHECK(hole.b > 2 * hole.r, "the ground through the hole: %d %d %d", hole.r, hole.g, hole.b);
}

namespace {

// Two stacked boxes of 0.5 x 1 x 0.5 m: the lower one (y 0..1) moved by joint 0, the upper one (y 1..2) by joint 1;
// the middle row of the upper box is shared half and half.
struct SkinnedBars {
    MeshData mesh;
    std::vector<SkinVertex> skin;
    MeshDesc desc() const { return {mesh.vertices, mesh.indices, "bars", skin, 2}; }
};

SkinnedBars skinnedBars() {
    SkinnedBars out;
    for (int part = 0; part < 2; ++part) {
        const MeshData box = boxMesh(glm::vec3(0.25f, 0.5f, 0.25f));
        const auto base = std::uint32_t(out.mesh.vertices.size());
        for (Vertex v : box.vertices) {
            v.position.y += 0.5f + float(part);
            out.mesh.vertices.push_back(v);
            SkinVertex s;
            s.joints = {std::uint16_t(part), 0, 0, 0};
            out.skin.push_back(s);
        }
        for (std::uint32_t i : box.indices) out.mesh.indices.push_back(base + i);
    }
    return out;
}

} // namespace

QUENCH_TEST(renderer_skins_on_the_gpu) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const SkinnedBars bars = skinnedBars();
    Result<MeshId> mesh = scene.addMesh(bars.desc());
    REQUIRE(mesh, "%s", mesh.error().c_str());
    CHECK(scene.jointCount(*mesh) == 2, "%u joints", scene.jointCount(*mesh));
    const MaterialId red = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.05f, 0.05f, 1.0f)});
    const InstanceId instance = scene.addInstance({.mesh = *mesh, .material = red});
    addSun(scene, glm::vec3(-0.3f, -1.0f, -0.5f));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0.75f, 1.0f, 6.0f), glm::vec3(0.75f, 1.0f, 0.0f));
    const glm::vec3 upper(0.0f, 1.6f, 0.25f), moved(1.5f, 0.6f, 0.25f);
    const auto isRed = [](Rgba8 c) { return c.r > 2 * c.b && c.r > 60; };

    // Without a palette: the bind pose.
    std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(isRed(at(pixels, pixelOf(view, upper))), "bind pose: the upper bar is drawn");
    CHECK(!isRed(at(pixels, pixelOf(view, moved))), "bind pose: nothing to the right");
    CHECK(renderer->stats().skinnedInstances == 1 && renderer->stats().skinnedVertices == bars.mesh.vertices.size(),
          "stats: %u skinned instances, %u vertices", renderer->stats().skinnedInstances,
          renderer->stats().skinnedVertices);

    // Joint 1 moves the upper bar 1.5 m right and 1 m down, next to the lower one.
    const std::array<glm::mat4, 2> palette{glm::mat4(1.0f), glm::translate(glm::mat4(1.0f), {1.5f, -1.0f, 0.0f})};
    scene.setJointPalette(instance, palette);
    pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(!isRed(at(pixels, pixelOf(view, upper))), "posed: the upper bar left its bind place");
    CHECK(isRed(at(pixels, pixelOf(view, moved))), "posed: the upper bar is drawn at its new place");
    CHECK(isRed(at(pixels, pixelOf(view, glm::vec3(0.0f, 0.5f, 0.25f)))), "posed: the lower bar stays");

    // Culling uses the posed bounds: the bind pose is out of view, the pose brings it in.
    scene.setTransform(instance, glm::translate(glm::mat4(1.0f), {-20.0f, 0.0f, 0.0f}), true);
    const std::array<glm::mat4, 2> back{glm::translate(glm::mat4(1.0f), {20.0f, 0.0f, 0.0f}),
                                        glm::translate(glm::mat4(1.0f), {21.5f, -1.0f, 0.0f})};
    scene.setJointPalette(instance, back, true);
    pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().culled == 0, "%u culled", renderer->stats().culled);
    CHECK(isRed(at(pixels, pixelOf(view, moved))), "posed back into view from 20 m away");
}

// A palette that does not change (a held animation) is not skinned again: the vertices are copied from the previous
// frame's, and the image is the same as with skinning.
QUENCH_TEST(renderer_reuses_unchanged_skins) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const SkinnedBars bars = skinnedBars();
    Result<MeshId> mesh = scene.addMesh(bars.desc());
    REQUIRE(mesh, "%s", mesh.error().c_str());
    const MaterialId red = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.05f, 0.05f, 1.0f)});
    // A second instance, added first: hidden in one frame, it can move the other's range in the skinned buffer.
    const InstanceId other = scene.addInstance(
        {.mesh = *mesh, .material = red, .transform = glm::translate(glm::mat4(1.0f), {-1.5f, 0.0f, 0.0f})});
    const InstanceId instance = scene.addInstance({.mesh = *mesh, .material = red});
    addSun(scene, glm::vec3(-0.3f, -1.0f, -0.5f));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0.75f, 1.0f, 6.0f), glm::vec3(0.75f, 1.0f, 0.0f));
    const std::array<glm::mat4, 2> palette{glm::mat4(1.0f), glm::translate(glm::mat4(1.0f), {1.5f, -1.0f, 0.0f})};
    const std::array<glm::mat4, 2> otherPalette{glm::mat4(1.0f), glm::translate(glm::mat4(1.0f), {0.0f, 0.3f, 0.0f})};

    scene.setJointPalette(instance, palette);
    scene.setJointPalette(other, otherPalette);
    const std::vector<Rgba8> skinned = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().skinnedInstances == 2 && renderer->stats().skinnedReused == 0,
          "first frame: %u skinned, %u reused", renderer->stats().skinnedInstances, renderer->stats().skinnedReused);
    for (int frame = 0; frame < 3; ++frame) {
        scene.setJointPalette(instance, palette); // the same matrices: no change
        scene.setVisible(other, frame != 1);
        const std::vector<Rgba8> held = renderOnce(device, *renderer, scene, view, *target);
        const std::uint32_t expected = frame == 0 ? 2u : 1u;
        CHECK(renderer->stats().skinnedReused == expected, "frame %d: %u reused, expected %u", frame,
              renderer->stats().skinnedReused, expected);
        const bool same = std::equal(held.begin(), held.end(), skinned.begin(), skinned.end(),
                                     [](Rgba8 x, Rgba8 y) { return std::memcmp(&x, &y, sizeof(Rgba8)) == 0; });
        if (frame != 1) CHECK(same, "frame %d: the same image as when skinned", frame);
        CHECK(renderer->stats().movedInstances == 0, "frame %d: an unchanged pose has no motion", frame);
    }
    const std::array<glm::mat4, 2> changed{glm::mat4(1.0f), glm::translate(glm::mat4(1.0f), {1.4f, -1.0f, 0.0f})};
    scene.setJointPalette(instance, changed);
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().skinnedReused == 1, "a changed palette is skinned again (the other one is reused): %u",
          renderer->stats().skinnedReused);
}

namespace {

// A bar of 0.4 x 2 x 0.4 m standing on y = 0, in 20 segments: joint 0 moves it below 0.5 m, joint 1 above 1.5 m, and
// the weights go linearly from one to the other in between.
SkinnedBars twistBar() {
    SkinnedBars out;
    for (int segment = 0; segment < 20; ++segment) {
        const MeshData box = boxMesh(glm::vec3(0.2f, 0.05f, 0.2f));
        const auto base = std::uint32_t(out.mesh.vertices.size());
        for (Vertex v : box.vertices) {
            v.position.y += 0.05f + 0.1f * float(segment);
            out.mesh.vertices.push_back(v);
            const float upper = std::clamp(v.position.y - 0.5f, 0.0f, 1.0f);
            SkinVertex s;
            s.joints = {0, 1, 0, 0};
            s.weights = {std::uint16_t(std::lround((1.0f - upper) * 65535.0f)),
                         std::uint16_t(std::lround(upper * 65535.0f)), 0, 0};
            out.skin.push_back(s);
        }
        for (std::uint32_t i : box.indices) out.mesh.indices.push_back(base + i);
    }
    return out;
}

// The width in pixels of what is red in the image row of height y (the bar seen from the front, at x = 0).
int redWidth(const std::vector<Rgba8>& pixels, const View& view, float y) {
    const int row = pixelOf(view, {0.0f, y, 0.0f}).y;
    int count = 0;
    for (std::uint32_t x = 0; x < kSize; ++x) {
        const Rgba8 c = at(pixels, {int(x), row});
        count += c.r > 2 * c.b && c.r > 60 ? 1 : 0;
    }
    return count;
}

} // namespace

// The upper joint twisted by 180 degrees about the bar: linear blending pulls the middle of the bar onto its axis (the
// candy wrapper), dual quaternions turn it by 90 degrees and keep its width. With joints that only move, the two are
// the same; a uniform scale is kept by both.
QUENCH_TEST(renderer_dual_quaternion_skinning) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const SkinnedBars bar = twistBar();
    Result<MeshId> mesh = scene.addMesh(bar.desc());
    REQUIRE(mesh, "%s", mesh.error().c_str());
    const MaterialId red = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.05f, 0.05f, 1.0f)});
    const InstanceId instance = scene.addInstance({.mesh = *mesh, .material = red});
    addSun(scene, glm::vec3(-0.3f, -1.0f, -0.5f));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0.0f, 1.0f, 2.5f), glm::vec3(0.0f, 1.0f, 0.0f)); // y -0.2 to 2.2 in view
    const float full = float(pixelOf(view, {0.2f, 1.0f, 0.2f}).x - pixelOf(view, {-0.2f, 1.0f, 0.2f}).x);

    const auto render = [&](Skinning skinning, std::span<const glm::mat4> palette) {
        scene.setSkinning(instance, skinning);
        scene.setJointPalette(instance, palette, true);
        return renderOnce(device, *renderer, scene, view, *target);
    };
    const std::array<glm::mat4, 2> twist{glm::mat4(1.0f),
                                         glm::rotate(glm::mat4(1.0f), glm::radians(180.0f), {0.0f, 1.0f, 0.0f})};
    const std::vector<Rgba8> linear = render(Skinning::Linear, twist);
    const std::vector<Rgba8> dual = render(Skinning::DualQuaternion, twist);
    CHECK(renderer->stats().skinnedInstances == 1, "%u skinned", renderer->stats().skinnedInstances);
    const int linearMiddle = redWidth(linear, view, 1.0f), dualMiddle = redWidth(dual, view, 1.0f);
    CHECK(float(linearMiddle) < 0.15f * full, "linear: the middle collapses (%d of %.0f pixels)", linearMiddle,
          double(full));
    CHECK(float(dualMiddle) > 0.85f * full, "dual quaternion: the middle keeps its width (%d of %.0f pixels)",
          dualMiddle, double(full));
    for (const float y : {0.25f, 1.75f}) {
        CHECK(float(redWidth(linear, view, y)) > 0.85f * full && float(redWidth(dual, view, y)) > 0.85f * full,
              "y %.2f, one joint: the full width in both (%d, %d of %.0f)", double(y), redWidth(linear, view, y),
              redWidth(dual, view, y), double(full));
    }
    // A quarter of the way up the blend (weights 0.75 and 0.25): linear at half the width, dual quaternion turned by
    // 45 degrees and seen across the square's diagonal.
    const int linearQuarter = redWidth(linear, view, 0.75f), dualQuarter = redWidth(dual, view, 0.75f);
    CHECK(std::abs(float(linearQuarter) - 0.5f * full) < 0.25f * full, "linear at 0.75 m: %d of %.0f", linearQuarter,
          double(full));
    CHECK(std::abs(float(dualQuarter) - 1.414f * full) < 0.25f * full, "dual quaternion at 0.75 m: %d of %.0f",
          dualQuarter, double(full));

    const std::array<glm::mat4, 2> moved{glm::translate(glm::mat4(1.0f), {0.3f, 0.0f, 0.0f}),
                                         glm::translate(glm::mat4(1.0f), {-0.2f, 0.3f, 0.0f})};
    const std::vector<Rgba8> movedLinear = render(Skinning::Linear, moved);
    const std::vector<Rgba8> movedDual = render(Skinning::DualQuaternion, moved);
    int differing = 0;
    for (std::size_t i = 0; i < movedLinear.size(); ++i)
        differing += std::abs(sum(movedLinear[i]) - sum(movedDual[i])) > 16 ? 1 : 0;
    CHECK(differing <= 2, "joints that only move: the same image (%d pixels differ)", differing);

    const glm::mat4 rigid =
        glm::rotate(glm::translate(glm::mat4(1.0f), {0.25f, 0.15f, 0.0f}), 0.6f, {0.0f, 0.0f, 1.0f});
    const std::array<glm::mat4, 2> rigidPair{rigid, rigid};
    const std::vector<Rgba8> rigidLinear = render(Skinning::Linear, rigidPair);
    const std::vector<Rgba8> rigidDual = render(Skinning::DualQuaternion, rigidPair);
    differing = 0;
    for (std::size_t i = 0; i < rigidLinear.size(); ++i)
        differing += std::abs(sum(rigidLinear[i]) - sum(rigidDual[i])) > 16 ? 1 : 0;
    CHECK(differing <= 2, "one rigid motion (turned and moved): the same image (%d pixels differ)", differing);

    const std::array<glm::mat4, 2> scaled{
        glm::mat4(1.0f), glm::scale(glm::translate(glm::mat4(1.0f), {0.0f, -1.0f, 0.0f}), glm::vec3(2.0f))};
    const std::vector<Rgba8> scaledDual = render(Skinning::DualQuaternion, scaled);
    CHECK(float(redWidth(scaledDual, view, 2.1f)) > 1.7f * full, "a uniform scale of 2 is kept: %d of %.0f",
          redWidth(scaledDual, view, 2.1f), double(full));
}

QUENCH_TEST(renderer_skinned_motion_vectors) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.antiAliasing = AntiAliasing::Taa;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().antiAliasing != AntiAliasing::Taa) QUENCH_SKIP("no TAA on this device");
    Scene scene(device);
    const SkinnedBars bars = skinnedBars();
    Result<MeshId> mesh = scene.addMesh(bars.desc());
    REQUIRE(mesh, "%s", mesh.error().c_str());
    const InstanceId instance = scene.addInstance({.mesh = *mesh, .material = scene.addMaterial({})});
    addSun(scene, glm::vec3(-0.3f, -1.0f, -0.5f));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0.75f, 1.0f, 6.0f), glm::vec3(0.75f, 1.0f, 0.0f));
    for (int frame = 0; frame < 4; ++frame) {
        const std::array<glm::mat4, 2> palette{
            glm::mat4(1.0f), glm::translate(glm::mat4(1.0f), glm::vec3(0.1f * float(frame), 0.0f, 0.0f))};
        scene.setJointPalette(instance, palette);
        renderOnce(device, *renderer, scene, view, *target);
        CHECK(renderer->stats().movedInstances == 1, "frame %d: %u in the motion vectors", frame,
              renderer->stats().movedInstances);
    }
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().movedInstances == 0, "an unchanged pose has no motion");
    const std::array<glm::mat4, 2> jump{glm::mat4(1.0f), glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0, 0))};
    scene.setJointPalette(instance, jump, true);
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().movedInstances == 0, "a teleported pose has no motion");
}

// Cut-out and translucent casters draw the skinned vertices into the cascades too: a skinned panel posed 2.5 m
// toward -z shadows the ground there, and its bind place stays lit.
QUENCH_TEST(renderer_skinned_cutout_and_translucent_shadows) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.sky = false;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().shadowCascades == 0) QUENCH_SKIP("no shadow maps on this device");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(0.5f), .roughness = 0.9f})});
    const MeshData plane = planeMesh(glm::vec2(1.0f));
    const std::vector<SkinVertex> skin(plane.vertices.size()); // every vertex on joint 0
    Result<MeshId> panel = scene.addMesh({plane.vertices, plane.indices, "skinned panel", skin, 1});
    REQUIRE(panel, "%s", panel.error().c_str());
    const std::vector<std::byte> cut = halfCutPixels();
    Result<TextureId> texture = scene.addTexture({.width = 16, .height = 16, .pixels = cut, .mipmaps = false});
    REQUIRE(texture, "%s", texture.error().c_str());
    MaterialDesc fence{.alphaCutoff = 0.5f};
    fence.textures[0] = *texture;
    const MaterialId fenceMaterial = scene.addMaterial(fence);
    const MaterialId glassMaterial =
        scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 0.5f), .blend = BlendMode::AlphaBlend});
    const InstanceId caster = scene.addInstance({.mesh = *panel, .material = fenceMaterial, .transform = kPanelPlace});
    const std::array<glm::mat4, 1> posed{glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -2.5f})};
    scene.setJointPalette(caster, posed, true);
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // The posed panel (z -3.5..-1.5) shadows the ground at x 1..3 there, its holes (x < 0 on the panel) at x 1..2;
    // the bind pose would shadow z -1..1.
    const glm::ivec2 hole = pixelOf(kTopView, {1.5f, 0, -2.5f}), solid = pixelOf(kTopView, {2.5f, 0, -2.5f}),
                     bindPlace = pixelOf(kTopView, {2.5f, 0, 0.3f}), lit = pixelOf(kTopView, {-3.0f, 0, -2.5f});

    std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, kTopView, *target);
    REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
    CHECK(renderer->stats().skinnedInstances == 1, "%u skinned instances", renderer->stats().skinnedInstances);
    int l = sum(at(pixels, lit));
    CHECK(sum(at(pixels, solid)) * 10 < l * 7, "cut-out: the posed solid half shadows: %d vs lit %d",
          sum(at(pixels, solid)), l);
    CHECK(std::abs(sum(at(pixels, hole)) - l) * 20 < l, "cut-out: light passes the posed holes: %d vs lit %d",
          sum(at(pixels, hole)), l);
    CHECK(std::abs(sum(at(pixels, bindPlace)) - l) * 20 < l, "cut-out: no shadow at the bind place: %d vs lit %d",
          sum(at(pixels, bindPlace)), l);

    scene.setInstanceMaterial(caster, glassMaterial);
    pixels = renderOnce(device, *renderer, scene, kTopView, *target);
    REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
    const glm::vec3 open = sceneValue(at(pixels, lit)), behind = sceneValue(at(pixels, solid)),
                    bind = sceneValue(at(pixels, bindPlace));
    std::printf("  translucent: posed %.3f, bind place %.3f of lit\n", double(behind.g / open.g),
                double(bind.g / open.g));
    CHECK(std::abs(behind.g / open.g - 0.5f) < 0.1f, "translucent: half the light behind the posed panel: %.3f",
          double(behind.g / open.g));
    CHECK(std::abs(bind.g / open.g - 1.0f) < 0.05f, "translucent: the bind place is lit: %.3f",
          double(bind.g / open.g));
    if (renderer->effects().translucentShadows == TranslucentShadows::Map)
        CHECK(renderer->stats().transmittanceDraws >= 1, "transmittance draws %u",
              renderer->stats().transmittanceDraws);
}

QUENCH_TEST(renderer_rejects_bad_skins) {
    QUENCH_GPU_DEVICE(device);
    Scene scene(device);
    SkinnedBars bars = skinnedBars();
    MeshDesc desc = bars.desc();
    desc.skin = std::span(bars.skin).first(bars.skin.size() - 1);
    CHECK(!scene.addMesh(desc), "a skin entry per vertex");
    desc = bars.desc();
    desc.jointCount = 0;
    CHECK(!scene.addMesh(desc), "joints needed");
    bars.skin[3].joints[1] = 7;
    bars.skin[3].weights = {40000, 25535, 0, 0};
    Result<MeshId> bad = scene.addMesh(bars.desc());
    CHECK(!bad && bad.error().find("joint 7") != std::string::npos, "joint out of range: %s",
          bad ? "accepted" : bad.error().c_str());
    bars.skin[3].weights = {65535, 0, 0, 0}; // a zero weight may name any joint
    CHECK(scene.addMesh(bars.desc()), "an unused joint index is ignored");
    CHECK(scene.meshCount() == 1, "%u meshes", scene.meshCount());
}

namespace {

// The renderer's blend shapes on the CPU, as Scene::setMorphWeights documents them: the weighted offsets added, the
// normal normalized, the tangent made perpendicular to it and normalized.
std::vector<Vertex> morphOnCpu(std::span<const Vertex> base, std::span<const MorphVertex> morphs,
                               std::span<const float> weights) {
    std::vector<Vertex> out(base.begin(), base.end());
    for (std::size_t v = 0; v < out.size(); ++v) {
        glm::vec3 dp(0.0f), dn(0.0f), dt(0.0f);
        for (std::size_t k = 0; k < weights.size(); ++k) {
            const MorphVertex& m = morphs[k * base.size() + v];
            dp += weights[k] * m.position;
            dn += weights[k] * m.normal;
            dt += weights[k] * m.tangent;
        }
        out[v].position += dp;
        out[v].normal = glm::normalize(out[v].normal + dn);
        glm::vec3 t = glm::vec3(out[v].tangent) + dt;
        t = glm::normalize(t - out[v].normal * glm::dot(out[v].normal, t));
        out[v].tangent = glm::vec4(t, out[v].tangent.w);
    }
    return out;
}

// Two blend shapes of a mesh: "stretch" (its top 0.6 m up and 0.2 m out in x, its normals tilted up, its tangents
// turned toward +z) and "shift" (all of it 3.5 m along +x).
std::vector<MorphVertex> stretchAndShift(std::span<const Vertex> vertices, float top) {
    std::vector<MorphVertex> out(vertices.size() * 2);
    for (std::size_t v = 0; v < vertices.size(); ++v) {
        const glm::vec3 p = vertices[v].position;
        if (p.y > top - 1e-4f) out[v].position = {p.x > 0.0f ? 0.2f : -0.2f, 0.6f, 0.0f};
        out[v].normal = {0.0f, 0.3f, 0.0f};
        out[v].tangent = {0.0f, 0.0f, 0.4f};
        out[vertices.size() + v].position = {3.5f, 0.0f, 0.0f};
    }
    return out;
}

struct PixelDiff {
    int differing = 0; // pixels with a channel more than 2 apart
    int largest = 0;
};
PixelDiff pixelDiff(const std::vector<Rgba8>& a, const std::vector<Rgba8>& b) {
    PixelDiff d;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        const int m = std::max({std::abs(a[i].r - b[i].r), std::abs(a[i].g - b[i].g), std::abs(a[i].b - b[i].b)});
        d.largest = std::max(d.largest, m);
        d.differing += m > 2 ? 1 : 0;
    }
    return d;
}

bool sameImage(const std::vector<Rgba8>& a, const std::vector<Rgba8>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](Rgba8 x, Rgba8 y) { return std::memcmp(&x, &y, sizeof(Rgba8)) == 0; });
}

} // namespace

// Blend shapes on a rigid box, lit through a normal map (so the tangents matter): at weight 0 the image is the one of
// the mesh without blend shapes, bit for bit; at other weights the one of a mesh built from the morphed vertices on
// the CPU. A shape that moves the box into view counts for culling, and a change of weights moves it.
QUENCH_TEST(renderer_blend_shapes) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshData box = boxMesh(glm::vec3(0.5f));
    const std::vector<MorphVertex> morphs = stretchAndShift(box.vertices, 0.5f);
    MeshDesc desc = box.desc();
    desc.morphs = morphs;
    desc.morphTargetCount = 2;
    Result<MeshId> morphMesh = scene.addMesh(desc);
    REQUIRE(morphMesh, "%s", morphMesh.error().c_str());
    CHECK(scene.morphTargetCount(*morphMesh) == 2 && scene.jointCount(*morphMesh) == 0, "%u targets",
          scene.morphTargetCount(*morphMesh));
    const MeshId plainMesh = addMesh(scene, box);
    std::vector<std::byte> pixels(4 * 4 * 4, std::byte{255});
    for (std::size_t i = 0; i < 16; ++i) pixels[i * 4 + 0] = std::byte{60}; // the normal map's normals toward -u
    Result<TextureId> normals = scene.addTexture({.width = 4, .height = 4, .pixels = pixels, .srgb = false});
    REQUIRE(normals, "%s", normals.error().c_str());
    MaterialDesc material{.baseColor = glm::vec4(0.8f, 0.3f, 0.1f, 1.0f), .roughness = 0.5f};
    material.textures[2] = *normals;
    const MaterialId orange = scene.addMaterial(material);
    const glm::mat4 place = glm::rotate(glm::mat4(1.0f), 0.5f, {0.0f, 1.0f, 0.0f});
    const InstanceId morphed = scene.addInstance({.mesh = *morphMesh, .material = orange, .transform = place});
    const InstanceId plain = scene.addInstance({.mesh = plainMesh, .material = orange, .transform = place});
    addSun(scene, glm::normalize(glm::vec3(-0.4f, -1.0f, -0.6f)));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0.0f, 1.2f, 3.5f), glm::vec3(0.0f, 0.4f, 0.0f));
    InstanceId cpu{};
    const auto show = [&](InstanceId instance) {
        for (const InstanceId i : {morphed, plain, cpu})
            if (i) scene.setVisible(i, i == instance);
        return renderOnce(device, *renderer, scene, view, *target);
    };

    const std::vector<Rgba8> reference = show(plain);
    const std::vector<Rgba8> rest = show(morphed);
    CHECK(sameImage(rest, reference), "no weights: the mesh's own vertices, bit for bit (%d pixels differ)",
          pixelDiff(rest, reference).differing);
    CHECK(renderer->stats().skinnedInstances == 1, "a rigid mesh with blend shapes is deformed: %u",
          renderer->stats().skinnedInstances);

    for (const std::array<float, 2> weights :
         {std::array{1.0f, 0.0f}, std::array{0.6f, -0.15f}, std::array{1.4f, 0.1f}}) {
        scene.setMorphWeights(morphed, weights);
        const std::vector<Rgba8> gpu = show(morphed);
        const std::vector<Vertex> vertices = morphOnCpu(box.vertices, morphs, weights);
        Result<MeshId> built = scene.addMesh({vertices, box.indices, "morphed on the CPU"});
        REQUIRE(built, "%s", built.error().c_str());
        cpu = scene.addInstance({.mesh = *built, .material = orange, .transform = place});
        const std::vector<Rgba8> expected = show(cpu);
        const PixelDiff d = pixelDiff(gpu, expected);
        CHECK(d.differing <= 2 && !sameImage(gpu, reference),
              "weights %.2f %.2f: as the mesh morphed on the CPU (%d pixels more than 2 apart, at most %d)",
              double(weights[0]), double(weights[1]), d.differing, d.largest);
        scene.removeInstance(cpu);
        scene.removeMesh(*built);
        cpu = {};
    }
    scene.setMorphWeights(morphed, std::array{0.0f, 0.0f});
    CHECK(sameImage(show(morphed), reference), "weights back to 0: bit for bit again");
    show(morphed);
    CHECK(renderer->stats().skinnedReused == 1, "unchanged weights: the vertices reused (%u)",
          renderer->stats().skinnedReused);

    // Placed 3.5 m to its left, out of view; the shift brings it back, and the culling bounds follow.
    scene.setTransform(morphed, place * glm::translate(glm::mat4(1.0f), {-3.5f, 0.0f, 0.0f}), true);
    show(morphed);
    CHECK(renderer->stats().culled == 1, "out of view: %u culled", renderer->stats().culled);
    scene.setMorphWeights(morphed, std::array{0.0f, 1.0f});
    const std::vector<Rgba8> shifted = show(morphed);
    CHECK(renderer->stats().culled == 0 && pixelDiff(shifted, reference).differing <= 2,
          "shifted back into view: %u culled, %d pixels differ", renderer->stats().culled,
          pixelDiff(shifted, reference).differing);

    std::vector<MorphVertex> fewer(morphs.begin(), morphs.end() - 1);
    desc.morphs = fewer;
    Result<MeshId> bad = scene.addMesh(desc);
    CHECK(!bad && bad.error().find("morph offsets") != std::string::npos, "an offset per target and vertex: %s",
          bad ? "accepted" : bad.error().c_str());
}

// A skinned mesh: the blend shapes before the joints (in the bind pose, then turned and moved with the bar), and
// weight 0 bit for bit the skinned mesh without blend shapes, in both skinning methods.
QUENCH_TEST(renderer_blend_shapes_before_skinning) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const SkinnedBars bars = skinnedBars();
    const std::vector<MorphVertex> morphs = stretchAndShift(bars.mesh.vertices, 2.0f);
    MeshDesc desc = bars.desc();
    desc.morphs = morphs;
    desc.morphTargetCount = 2;
    Result<MeshId> morphMesh = scene.addMesh(desc);
    REQUIRE(morphMesh, "%s", morphMesh.error().c_str());
    Result<MeshId> plainMesh = scene.addMesh(bars.desc());
    REQUIRE(plainMesh, "%s", plainMesh.error().c_str());
    const MaterialId red = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.05f, 0.05f, 1.0f)});
    const InstanceId morphed = scene.addInstance({.mesh = *morphMesh, .material = red});
    const InstanceId plain = scene.addInstance({.mesh = *plainMesh, .material = red});
    addSun(scene, glm::vec3(-0.3f, -1.0f, -0.5f));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0.75f, 1.0f, 6.0f), glm::vec3(0.75f, 1.0f, 0.0f));
    // Joint 1 turns the upper bar by 90 degrees about z and moves it right.
    const std::array<glm::mat4, 2> palette{glm::mat4(1.0f),
                                           glm::rotate(glm::translate(glm::mat4(1.0f), {2.5f, 1.0f, 0.0f}),
                                                       glm::radians(-90.0f), glm::vec3(0.0f, 0.0f, 1.0f)) *
                                               glm::translate(glm::mat4(1.0f), {0.0f, -1.0f, 0.0f})};
    scene.setJointPalette(morphed, palette);
    scene.setJointPalette(plain, palette);
    InstanceId cpu{};
    const auto show = [&](InstanceId instance) {
        for (const InstanceId i : {morphed, plain, cpu})
            if (i) scene.setVisible(i, i == instance);
        return renderOnce(device, *renderer, scene, view, *target);
    };
    for (const Skinning skinning : {Skinning::Linear, Skinning::DualQuaternion}) {
        const char* name = skinning == Skinning::Linear ? "linear" : "dual quaternion";
        scene.setSkinning(morphed, skinning);
        scene.setSkinning(plain, skinning);
        scene.setMorphWeights(morphed, {});
        const std::vector<Rgba8> reference = show(plain);
        CHECK(sameImage(show(morphed), reference), "%s, no weights: the skinned mesh's image, bit for bit", name);
        const std::array weights{1.0f, 0.0f};
        scene.setMorphWeights(morphed, weights);
        const std::vector<Rgba8> gpu = show(morphed);
        const std::vector<Vertex> vertices = morphOnCpu(bars.mesh.vertices, morphs, weights);
        Result<MeshId> built = scene.addMesh({vertices, bars.mesh.indices, "morphed on the CPU", bars.skin, 2});
        REQUIRE(built, "%s", built.error().c_str());
        cpu = scene.addInstance({.mesh = *built, .material = red});
        scene.setSkinning(cpu, skinning);
        scene.setJointPalette(cpu, palette);
        const std::vector<Rgba8> expected = show(cpu);
        const PixelDiff d = pixelDiff(gpu, expected);
        CHECK(d.differing <= 2 && !sameImage(gpu, reference),
              "%s: morphed in the bind pose, then skinned (%d pixels more than 2 apart, at most %d)", name, d.differing,
              d.largest);
        scene.removeInstance(cpu);
        scene.removeMesh(*built);
        cpu = {};
    }
}

// Motion vectors (TAA) follow the weights as they follow a palette: a change has motion, unchanged weights none.
QUENCH_TEST(renderer_blend_shape_motion_vectors) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.antiAliasing = AntiAliasing::Taa;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().antiAliasing != AntiAliasing::Taa) QUENCH_SKIP("no TAA on this device");
    Scene scene(device);
    const MeshData box = boxMesh(glm::vec3(0.5f));
    const std::vector<MorphVertex> morphs = stretchAndShift(box.vertices, 0.5f);
    MeshDesc desc = box.desc();
    desc.morphs = morphs;
    desc.morphTargetCount = 2;
    Result<MeshId> mesh = scene.addMesh(desc);
    REQUIRE(mesh, "%s", mesh.error().c_str());
    const InstanceId instance = scene.addInstance({.mesh = *mesh, .material = scene.addMaterial({})});
    addSun(scene, glm::vec3(-0.3f, -1.0f, -0.5f));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0.0f, 1.2f, 3.5f), glm::vec3(0.0f, 0.4f, 0.0f));
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().movedInstances == 0, "no weights: no motion");
    for (int frame = 0; frame < 3; ++frame) {
        scene.setMorphWeights(instance, std::array{std::array{0.3f, 0.6f, 0.9f}[std::size_t(frame)]});
        renderOnce(device, *renderer, scene, view, *target);
        CHECK(renderer->stats().movedInstances == 1, "frame %d: %u in the motion vectors", frame,
              renderer->stats().movedInstances);
    }
    scene.setMorphWeights(instance, std::array{0.9f, 0.0f});
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().movedInstances == 0, "unchanged weights (the second given as 0) have no motion");
}

// ---------------------------------------------------------------- ray tracing and upscaling (native Metal backend)

namespace {

// Hard ray-traced shadows (one ray, no sun cone): comparable with the shadow maps pixel by pixel.
RenderSettings rayTraced(RenderSettings s) {
    s.sunShadows = SunShadows::RayTraced;
    s.shadowRays = 1;
    s.shadowSoftness = 0.0f;
    return s;
}

// Without gpu::Caps::rayTracing the renderer keeps the shadow maps.
bool rayTracingActive(gpu::Device& device, const Renderer& renderer) {
    const bool named = std::ranges::any_of(renderer.fallbacks(), [](const std::string& line) {
        return line.starts_with("ray-traced shadows: ") && line.ends_with("; shadow maps");
    });
    if (renderer.effects().sunShadows == SunShadows::RayTraced) {
        CHECK(!named, "no fallback named while the rays run");
        return true;
    }
    CHECK(!device.caps().rayTracing, "ray tracing on the device, shadow maps in the renderer");
    CHECK(renderer.effects().shadowCascades > 0, "the fallback has shadow maps");
    CHECK(named, "Renderer::fallbacks names the shadow fallback and its reason");
    return false;
}

// Mean absolute difference per channel (0..255) and the share of pixels with a channel more than 16 apart.
struct ImageDiff {
    double mean = 0.0;
    double over16 = 0.0;
};
ImageDiff compare(const std::vector<Rgba8>& a, const std::vector<Rgba8>& b) {
    ImageDiff d;
    if (a.size() != b.size() || a.empty()) return {255.0, 1.0};
    for (std::size_t i = 0; i < a.size(); ++i) {
        const int dr = std::abs(a[i].r - b[i].r), dg = std::abs(a[i].g - b[i].g), db = std::abs(a[i].b - b[i].b);
        d.mean += double(dr + dg + db) / 3.0;
        if (std::max({dr, dg, db}) > 16) d.over16 += 1.0;
    }
    d.mean /= double(a.size());
    d.over16 /= double(a.size());
    return d;
}

} // namespace

// An opaque box over the ground: the ray-traced shadow lies where the shadow map's does, and follows the box when it
// moves (the top level is built every frame).
QUENCH_TEST(renderer_ray_traced_shadows_match_shadow_maps) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().shadowCascades == 0) QUENCH_SKIP("no shadow maps on this device");
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    const InstanceId caster =
        scene.addInstance({.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {0, 1.5f, 0})});
    addSun(scene, kSunDown); // the box's shadow falls 1.5 m toward +x
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const std::vector<Rgba8> maps = renderOnce(device, *renderer, scene, kTopView, *target);

    renderer->setSettings(rayTraced(settings));
    if (!rayTracingActive(device, *renderer)) QUENCH_SKIP("no ray tracing: shadow maps");
    CHECK(renderer->effects().shadowCascades == 0, "no shadow maps with ray-traced shadows");
    const std::vector<Rgba8> rays = renderOnce(device, *renderer, scene, kTopView, *target);
    REQUIRE(rays.size() == kSize * kSize, "%zu pixels", rays.size());
    const RenderStats& stats = renderer->stats();
    CHECK(stats.rayInstances == 2 && stats.rayBuilds == 2 && stats.shadowDraws == 0,
          "%u instances in the top level, %u bottom levels built, %u shadow draws", stats.rayInstances, stats.rayBuilds,
          stats.shadowDraws);
    const glm::ivec2 shadow = pixelOf(kTopView, {1.5f, 0, 0}), lit = pixelOf(kTopView, {-3.0f, 0, 0});
    const ImageDiff d = compare(maps, rays);
    std::printf("  shadow %d (maps %d), lit %d (maps %d); image: mean %.2f, %.2f%% over 16\n", sum(at(rays, shadow)),
                sum(at(maps, shadow)), sum(at(rays, lit)), sum(at(maps, lit)), d.mean, d.over16 * 100.0);
    CHECK(sum(at(rays, shadow)) * 10 < sum(at(rays, lit)) * 7, "the ray-traced shadow is darker: %d vs %d",
          sum(at(rays, shadow)), sum(at(rays, lit)));
    CHECK(std::abs(sum(at(rays, shadow)) - sum(at(maps, shadow))) <= 6 &&
              std::abs(sum(at(rays, lit)) - sum(at(maps, lit))) <= 6,
          "as the shadow maps: shadow %d vs %d, lit %d vs %d", sum(at(rays, shadow)), sum(at(maps, shadow)),
          sum(at(rays, lit)), sum(at(maps, lit)));
    // The shadow maps' edges are filtered over about a texel, the hard ray-traced ones are not.
    CHECK(d.mean < 1.5 && d.over16 < 0.03, "image: mean %.2f, %.2f%% over 16", d.mean, d.over16 * 100.0);

    // The box moves 2 m toward -z: the next frame's top level has it there.
    scene.setTransform(caster, glm::translate(glm::mat4(1.0f), {0, 1.5f, -2.0f}));
    const std::vector<Rgba8> moved = renderOnce(device, *renderer, scene, kTopView, *target);
    REQUIRE(moved.size() == kSize * kSize, "%zu pixels", moved.size());
    const glm::ivec2 newShadow = pixelOf(kTopView, {1.5f, 0, -2.0f});
    CHECK(std::abs(sum(at(moved, shadow)) - sum(at(moved, lit))) * 20 < sum(at(moved, lit)) &&
              sum(at(moved, newShadow)) * 10 < sum(at(moved, lit)) * 7,
          "the shadow moved with the box: old place %d, new place %d, lit %d", sum(at(moved, shadow)),
          sum(at(moved, newShadow)), sum(at(moved, lit)));
    CHECK(renderer->stats().rayBuilds == 0, "no bottom level rebuilt for a move: %u", renderer->stats().rayBuilds);
}

// At 46.5 m a bias of 0.002 times the view depth starts above this entire rail. Its shadow is
// five pixels wide in a narrow field of view, even when the scene is kilometres from the origin.
QUENCH_TEST(renderer_ray_traced_sun_keeps_thin_casters) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = rayTraced(shadowSettings());
    settings.shadowDistance = 100.0f;
    settings.sky = false;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().shadowCascades == 0 && renderer->effects().sunShadows != SunShadows::RayTraced)
        QUENCH_SKIP("no shadow maps on this device");
    if (!rayTracingActive(device, *renderer)) QUENCH_SKIP("no ray tracing: shadow maps");
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    for (const glm::vec3 place : {glm::vec3(0.0f), glm::vec3(-1800.3f, 2.1f, -2840.7f)}) {
        Scene scene(device);
        scene.setEnvironment(sunOnly());
        const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
        const glm::mat4 frame = glm::translate(glm::mat4(1.0f), place);
        scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(1.0f))), .material = grey, .transform = frame});
        scene.addInstance({.mesh = addMesh(scene, boxMesh({0.012f, 0.008f, 0.1f})),
                           .material = grey,
                           .transform = glm::translate(frame, {0, 0.05f, 0})});
        addSun(scene, kSunDown); // The rail at x = 0 casts onto x = 30 to 70 mm.
        View view = lookAt(place + glm::vec3(0, 46.5f, 0), place, glm::vec3(0, 0, -1));
        view.fovY = 0.01f;
        const auto pixels = renderOnce(device, *renderer, scene, view, *target);
        REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
        const auto ground = [&](float x) { return sum(at(pixels, pixelOf(view, place + glm::vec3(x, 0, 0)))); };
        const int before = ground(-0.05f), shadow = ground(0.05f), after = ground(0.1f);
        std::printf("  at x %.1f m, ground %d, rail shadow %d, beyond %d\n", double(place.x), before, shadow, after);
        CHECK(before > 100 && std::abs(after - before) * 20 < before, "lit on both sides: %d and %d", before, after);
        CHECK(shadow * 2 < before, "the rail casts a shadow: %d vs %d", shadow, before);
    }
}

// Cut-out holes and translucent tints in ray-traced shadows: as in the shadow maps.
QUENCH_TEST(renderer_ray_traced_cutout_and_translucent_shadows) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.sky = false;
    Result<Renderer> renderer = Renderer::create(device, rayTraced(settings));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().shadowCascades == 0 && renderer->effects().sunShadows != SunShadows::RayTraced)
        QUENCH_SKIP("no shadow maps on this device");
    if (!rayTracingActive(device, *renderer)) QUENCH_SKIP("no ray tracing: shadow maps");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId panel = addMesh(scene, planeMesh(glm::vec2(1.0f)));
    const std::vector<std::byte> cut = halfCutPixels();
    Result<TextureId> texture = scene.addTexture({.width = 16, .height = 16, .pixels = cut, .mipmaps = false});
    REQUIRE(texture, "%s", texture.error().c_str());
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(0.5f), .roughness = 0.9f})});
    MaterialDesc fence{.alphaCutoff = 0.5f};
    fence.textures[0] = *texture;
    const InstanceId caster =
        scene.addInstance({.mesh = panel, .material = scene.addMaterial(fence), .transform = kPanelPlace});
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const glm::ivec2 hole = pixelOf(kTopView, {1.5f, 0, 0.3f}), solid = pixelOf(kTopView, {2.5f, 0, 0.3f}),
                     lit = pixelOf(kTopView, {-3.0f, 0, 0.3f});

    const auto both = [&](const char* what) {
        std::array<std::vector<Rgba8>, 2> images;
        for (int i = 0; i < 2; ++i) {
            renderer->setSettings(i == 0 ? settings : rayTraced(settings));
            images[std::size_t(i)] = renderOnce(device, *renderer, scene, kTopView, *target);
            images[std::size_t(i)].resize(kSize * kSize);
        }
        // The shadow maps' edges are filtered over about a texel, the hard ray-traced ones are not.
        const ImageDiff d = compare(images[0], images[1]);
        std::printf("  %s: image mean %.2f, %.2f%% over 16\n", what, d.mean, d.over16 * 100.0);
        CHECK(d.mean < 3.0 && d.over16 < 0.04, "%s: image mean %.2f, %.2f%% over 16", what, d.mean, d.over16 * 100.0);
        return images;
    };
    std::array<std::vector<Rgba8>, 2> images = both("cut-out");
    const std::vector<Rgba8>& rays = images[1];
    const int l = sum(at(rays, lit));
    CHECK(sum(at(rays, solid)) * 10 < l * 7, "the solid half shadows: %d vs lit %d", sum(at(rays, solid)), l);
    CHECK(std::abs(sum(at(rays, hole)) - l) * 20 < l, "light passes the holes: %d vs lit %d", sum(at(rays, hole)), l);
    CHECK(renderer->stats().rayInstances == 2, "%u instances in the top level", renderer->stats().rayInstances);

    // Sixteen distinct masks. Keep the first fifteen panels off camera and put the last one
    // into the test position. A missing alpha map would close the hole in the fence's shadow.
    scene.setVisible(caster, false);
    std::vector<InstanceId> extra;
    for (int i = 0; i < 16; ++i) {
        auto pixels = cut;
        if (i != 15) std::fill(pixels.begin(), pixels.end(), std::byte{255});
        auto mask = scene.addTexture({.width = 16, .height = 16, .pixels = pixels, .mipmaps = false});
        REQUIRE(mask, "%s", mask.error().c_str());
        fence.textures[0] = *mask;
        extra.push_back(
            scene.addInstance({.mesh = panel,
                               .material = scene.addMaterial(fence),
                               .transform = i == 15 ? kPanelPlace : glm::translate(kPanelPlace, {20.f + i, 0, 0})}));
    }
    // Toggle hit shading too. The array grows and the layer indices can change when reflections
    // start sharing the masks, then the shadow pass must still find them after reflections stop.
    for (bool reflections : {false, true, false}) {
        auto mode = rayTraced(settings);
        if (reflections) mode.reflections = Reflections::RayTraced;
        renderer->setSettings(mode);
        const auto many = renderOnce(device, *renderer, scene, kTopView, *target);
        CHECK(renderer->stats().rayInstances == 17, "%u instances in the top level", renderer->stats().rayInstances);
        const int through = sum(at(many, hole)), blocked = sum(at(many, solid)), open = sum(at(many, lit));
        std::printf("  16 masks: hole %d solid %d lit %d, %u layers\n", through, blocked, open,
                    renderer->stats().hitTextures);
        CHECK(std::abs(through - open) * 20 < open, "16th cut-out hole: %d vs lit %d", through, open);
        CHECK(blocked * 10 < open * 7, "16th solid half: %d vs lit %d", blocked, open);
    }
    for (auto id : extra) scene.setVisible(id, false);

    // Translucent: the transmittance of the shadow maps, (1 - a) * lerp(1, hue, a).
    MaterialDesc glass{.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 0.5f), .blend = BlendMode::AlphaBlend};
    const MaterialId glassMaterial = scene.addMaterial(glass);
    scene.setInstanceMaterial(caster, glassMaterial);
    scene.setVisible(caster, false);
    renderer->setSettings(rayTraced(settings));
    const std::vector<Rgba8> without = renderOnce(device, *renderer, scene, kTopView, *target);
    scene.setVisible(caster, true);
    const glm::vec3 open = sceneValue(at(without, solid));
    for (const glm::vec4 color : {glm::vec4(0.5f, 0.5f, 0.5f, 0.5f), glm::vec4(0.9f, 0.1f, 0.1f, 0.5f)}) {
        glass.baseColor = color;
        scene.setMaterial(glassMaterial, glass);
        images = both(color.g > 0.2f ? "translucent grey" : "translucent red");
        const glm::vec3 t = sceneValue(at(images[1], solid)) / open;
        const glm::vec3 m = sceneValue(at(images[0], solid)) / open;
        std::printf("  transmitted %.3f %.3f %.3f (maps %.3f %.3f %.3f)\n", double(t.r), double(t.g), double(t.b),
                    double(m.r), double(m.g), double(m.b));
        const glm::vec3 hue = glm::vec3(color) / std::max({color.r, color.g, color.b});
        const glm::vec3 expected = (1.0f - color.a) * glm::mix(glm::vec3(1.0f), hue, color.a);
        CHECK(glm::all(glm::lessThan(glm::abs(t - expected), glm::vec3(0.06f))),
              "transmitted %.3f %.3f %.3f, expected %.3f %.3f %.3f", double(t.r), double(t.g), double(t.b),
              double(expected.r), double(expected.g), double(expected.b));
    }
}

// A skinned panel posed away from its bind place: the ray-traced shadow is where the pose puts it, its bottom level
// refitted every frame.
QUENCH_TEST(renderer_ray_traced_skinned_shadows) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.sky = false;
    Result<Renderer> renderer = Renderer::create(device, rayTraced(settings));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!rayTracingActive(device, *renderer)) QUENCH_SKIP("no ray tracing: shadow maps");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(0.5f), .roughness = 0.9f})});
    const MeshData plane = planeMesh(glm::vec2(1.0f));
    const std::vector<SkinVertex> skin(plane.vertices.size()); // every vertex on joint 0
    Result<MeshId> panel = scene.addMesh({plane.vertices, plane.indices, "skinned panel", skin, 1});
    REQUIRE(panel, "%s", panel.error().c_str());
    const std::vector<std::byte> cut = halfCutPixels();
    Result<TextureId> texture = scene.addTexture({.width = 16, .height = 16, .pixels = cut, .mipmaps = false});
    REQUIRE(texture, "%s", texture.error().c_str());
    MaterialDesc fence{.alphaCutoff = 0.5f};
    fence.textures[0] = *texture;
    const InstanceId caster =
        scene.addInstance({.mesh = *panel, .material = scene.addMaterial(fence), .transform = kPanelPlace});
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const glm::ivec2 hole = pixelOf(kTopView, {1.5f, 0, -2.5f}), solid = pixelOf(kTopView, {2.5f, 0, -2.5f}),
                     bindPlace = pixelOf(kTopView, {2.5f, 0, 0.3f}), lit = pixelOf(kTopView, {-3.0f, 0, -2.5f});
    for (int frame = 0; frame < 3; ++frame) {
        // Toward -z by 2.5 m over three frames: the last frame's pose is the checked one.
        const std::array<glm::mat4, 1> posed{
            glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -2.5f + 0.5f * float(2 - frame)})};
        scene.setJointPalette(caster, posed, frame == 0);
        const std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, kTopView, *target);
        REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
        const RenderStats& stats = renderer->stats();
        CHECK(frame == 0 ? stats.rayBuilds == 2 && stats.rayRefits == 0 : stats.rayBuilds == 0 && stats.rayRefits == 1,
              "frame %d: %u built, %u refitted", frame, stats.rayBuilds, stats.rayRefits);
        if (frame < 2) continue;
        const int l = sum(at(pixels, lit));
        std::printf("  posed: solid %d, hole %d, bind place %d, lit %d\n", sum(at(pixels, solid)),
                    sum(at(pixels, hole)), sum(at(pixels, bindPlace)), l);
        CHECK(sum(at(pixels, solid)) * 10 < l * 7, "the posed solid half shadows: %d vs lit %d", sum(at(pixels, solid)),
              l);
        CHECK(std::abs(sum(at(pixels, hole)) - l) * 20 < l, "light passes the posed holes: %d vs lit %d",
              sum(at(pixels, hole)), l);
        CHECK(std::abs(sum(at(pixels, bindPlace)) - l) * 20 < l, "no shadow at the bind place: %d vs lit %d",
              sum(at(pixels, bindPlace)), l);
    }
}

// A rigid panel 2 m up whose blend shape moves it 2.5 m toward -z: the ray-traced shadow follows the weight (the
// panel's bottom level is built from the deformed vertices and refitted after).
QUENCH_TEST(renderer_ray_traced_blend_shape_shadows) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.sky = false;
    Result<Renderer> renderer = Renderer::create(device, rayTraced(settings));
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!rayTracingActive(device, *renderer)) QUENCH_SKIP("no ray tracing: shadow maps");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(0.5f), .roughness = 0.9f})});
    const MeshData plane = planeMesh(glm::vec2(1.0f));
    const std::vector<MorphVertex> away(plane.vertices.size(), MorphVertex{.position = {0.0f, 0.0f, -2.5f}});
    Result<MeshId> panel = scene.addMesh({.vertices = plane.vertices,
                                          .indices = plane.indices,
                                          .name = "panel with a blend shape",
                                          .morphs = away,
                                          .morphTargetCount = 1});
    REQUIRE(panel, "%s", panel.error().c_str());
    const InstanceId caster =
        scene.addInstance({.mesh = *panel, .material = scene.addMaterial({}), .transform = kPanelPlace});
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const glm::ivec2 moved = pixelOf(kTopView, {2.0f, 0, -2.5f}), rest = pixelOf(kTopView, {2.0f, 0, 0.3f}),
                     lit = pixelOf(kTopView, {-3.0f, 0, -2.5f});
    for (int frame = 0; frame < 2; ++frame) {
        if (frame == 1) scene.setMorphWeights(caster, std::array{1.0f});
        const std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, kTopView, *target);
        REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
        const RenderStats& stats = renderer->stats();
        CHECK(frame == 0 ? stats.rayBuilds == 2 && stats.rayRefits == 0 : stats.rayBuilds == 0 && stats.rayRefits == 1,
              "frame %d: %u built, %u refitted", frame, stats.rayBuilds, stats.rayRefits);
        const int l = sum(at(pixels, lit)), shadowed = sum(at(pixels, frame == 0 ? rest : moved)),
                  free = sum(at(pixels, frame == 0 ? moved : rest));
        std::printf("  weight %d: shadow %d, the other place %d, lit %d\n", frame, shadowed, free, l);
        CHECK(shadowed * 10 < l * 7 && std::abs(free - l) * 20 < l,
              "weight %d: the shadow where the panel is (%d), none where it is not (%d), lit %d", frame, shadowed, free,
              l);
    }
}

// Ray-traced ambient occlusion: the ground darkens next to a box standing on it, not far from it.
QUENCH_TEST(renderer_ray_traced_ambient_occlusion) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.ambientOcclusion = AmbientOcclusion::RayTraced;
    settings.occlusionRays = 8;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().ambientOcclusion != AmbientOcclusion::RayTraced) {
        CHECK(!device.caps().rayTracing, "ray tracing on the device, unused by the renderer");
        QUENCH_SKIP("no ray tracing: no ambient occlusion");
    }
    Scene scene(device);
    Environment e = sunOnly();
    e.skyAmbient = e.groundAmbient = glm::vec3(1.0f); // ambient light only
    scene.setEnvironment(e);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 1.0f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance({.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {0, 0.5f, 0})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // 0.1 m and 2 m from the box's side (the camera sees the ground beside its top), the box's top.
    const glm::ivec2 near = pixelOf(kTopView, {0.6f, 0, 0}), far = pixelOf(kTopView, {2.5f, 0, 0}),
                     top = pixelOf(kTopView, {0.0f, 1.0f, 0.0f});
    const std::vector<Rgba8> on = renderOnce(device, *renderer, scene, kTopView, *target);
    REQUIRE(on.size() == kSize * kSize, "%zu pixels", on.size());
    settings.ambientOcclusion = AmbientOcclusion::None;
    renderer->setSettings(settings);
    const std::vector<Rgba8> off = renderOnce(device, *renderer, scene, kTopView, *target);
    REQUIRE(off.size() == kSize * kSize, "%zu pixels", off.size());
    const float nearRatio = sceneValue(at(on, near)).g / sceneValue(at(off, near)).g;
    const float farRatio = sceneValue(at(on, far)).g / sceneValue(at(off, far)).g;
    const float topRatio = sceneValue(at(on, top)).g / sceneValue(at(off, top)).g;
    std::printf("  ambient light with occlusion: %.3f next to the box, %.3f away, %.3f on its top\n", double(nearRatio),
                double(farRatio), double(topRatio));
    CHECK(nearRatio < 0.9f, "occluded next to the box: %.3f", double(nearRatio));
    CHECK(std::abs(farRatio - 1.0f) < 0.03f && std::abs(topRatio - 1.0f) < 0.03f,
          "open ground and the box's top are not occluded: %.3f, %.3f", double(farRatio), double(topRatio));
}

// A surface with a vertex function is drawn away from its mesh, and the rays meet the mesh where it was: a ray from
// what the camera sees inside that place must not end on the inside of the mesh (a swaying trunk's lee side starts
// its rays inside the trunk the rays know). Two boxes are lifted out of view by their surface; a plate lies where
// each stood, 0.16 m under its top. The single-sided box lets the plate's rays out through its back and still
// occludes the ground beside its front; the double-sided one keeps its inside.
QUENCH_TEST(renderer_rays_pass_the_back_of_a_moved_surface) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.ambientOcclusion = AmbientOcclusion::RayTraced;
    settings.occlusionRays = 8;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().ambientOcclusion != AmbientOcclusion::RayTraced) {
        CHECK(!device.caps().rayTracing, "ray tracing on the device, unused by the renderer");
        QUENCH_SKIP("no ray tracing: no ambient occlusion");
    }
    Result<SurfaceId> surface =
        renderer->addSurface({.vertexShader = shaders::render_test.find("surface_vs"),
                              .fragmentShader = shaders::render_test.find("surface_fs"),
                              .shadowVertexShader = shaders::render_test.find("surface_shadow_vs"),
                              .name = "flat"});
    REQUIRE(surface, "%s", surface.error().c_str());
    Scene scene(device);
    Environment e = sunOnly();
    e.skyAmbient = e.groundAmbient = glm::vec3(1.0f); // ambient light only
    scene.setEnvironment(e);
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 1.0f});
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(10.0f))), .material = grey});
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MeshId plate = addMesh(scene, boxMesh(glm::vec3(0.2f, 0.02f, 0.2f)));
    const float singleX = -2.0f, doubleX = 2.0f;
    for (const float x : {singleX, doubleX}) {
        // Drawn 40 m up, behind the camera.
        scene.addInstance({.mesh = box,
                           .material = scene.addMaterial({.surface = *surface, .doubleSided = x == doubleX}),
                           .transform = glm::translate(glm::mat4(1.0f), {x, 0.5f, 0}),
                           .custom = glm::vec4(0.0f, 40.0f, 0.0f, 0.0f)});
        scene.addInstance(
            {.mesh = plate, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {x, 0.82f, 0})});
    }
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const glm::ivec2 inSingle = pixelOf(kTopView, {singleX, 0.84f, 0}),
                     inDouble = pixelOf(kTopView, {doubleX, 0.84f, 0}),
                     beside = pixelOf(kTopView, {singleX + 0.6f, 0, 0}), open = pixelOf(kTopView, {0, 0, 2.5f});
    const std::vector<Rgba8> on = renderOnce(device, *renderer, scene, kTopView, *target);
    REQUIRE(on.size() == kSize * kSize, "%zu pixels", on.size());
    settings.ambientOcclusion = AmbientOcclusion::None;
    renderer->setSettings(settings);
    const std::vector<Rgba8> off = renderOnce(device, *renderer, scene, kTopView, *target);
    REQUIRE(off.size() == kSize * kSize, "%zu pixels", off.size());
    const auto ratio = [&](glm::ivec2 p) { return sceneValue(at(on, p)).g / sceneValue(at(off, p)).g; };
    std::printf("  ambient light with occlusion: %.3f inside the single-sided box, %.3f inside the double-sided one, "
                "%.3f beside the single-sided one, %.3f in the open\n",
                double(ratio(inSingle)), double(ratio(inDouble)), double(ratio(beside)), double(ratio(open)));
    CHECK(sceneValue(at(off, inSingle)).g > 0.1f, "the plate is in view: %.3f",
          double(sceneValue(at(off, inSingle)).g));
    CHECK(ratio(inSingle) > 0.9f, "the rays leave through the back of the single-sided box: %.3f",
          double(ratio(inSingle)));
    CHECK(ratio(inDouble) < 0.6f, "a double-sided box keeps its inside: %.3f", double(ratio(inDouble)));
    CHECK(ratio(beside) < 0.95f, "its front still occludes the ground beside it: %.3f", double(ratio(beside)));
    CHECK(std::abs(ratio(open) - 1.0f) < 0.03f, "open ground is not occluded: %.3f", double(ratio(open)));
}

// Screen-space ambient occlusion (GTAO) on every backend, from a depth prepass of its own: the ground darkens next to
// a box standing on it, not far from it or on the box's top, as with the rays. With screenSpaceFallbacks it replaces
// ray-traced occlusion where the device cannot trace; where it can, asked for with traced sun shadows, it writes
// beside the sun's traced visibility.
QUENCH_TEST(renderer_screen_space_ambient_occlusion) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.ambientOcclusion = AmbientOcclusion::ScreenSpace;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().ambientOcclusion != AmbientOcclusion::ScreenSpace)
        QUENCH_SKIP("no depth buffer to sample: no screen-space ambient occlusion");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyAmbient = e.groundAmbient = glm::vec3(1.0f); // ambient light only
    scene.setEnvironment(e);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 1.0f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance({.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {0, 0.5f, 0})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const glm::ivec2 near = pixelOf(kTopView, {0.6f, 0, 0}), far = pixelOf(kTopView, {2.5f, 0, 0}),
                     top = pixelOf(kTopView, {0.0f, 1.0f, 0.0f});
    const std::vector<Rgba8> on = renderOnce(device, *renderer, scene, kTopView, *target);
    REQUIRE(on.size() == kSize * kSize, "%zu pixels", on.size());
    CHECK(renderer->stats().screenOcclusion && renderer->stats().screenPrepassDraws > 0,
          "GTAO ran after a prepass of %u draws", renderer->stats().screenPrepassDraws);
    settings.ambientOcclusion = AmbientOcclusion::None;
    renderer->setSettings(settings);
    const std::vector<Rgba8> off = renderOnce(device, *renderer, scene, kTopView, *target);
    REQUIRE(off.size() == kSize * kSize, "%zu pixels", off.size());
    CHECK(!renderer->stats().screenOcclusion && renderer->stats().screenPrepassDraws == 0,
          "no prepass without it: %u draws", renderer->stats().screenPrepassDraws);
    const auto ratio = [&](const std::vector<Rgba8>& with, glm::ivec2 p) {
        return sceneValue(at(with, p)).g / sceneValue(at(off, p)).g;
    };
    std::printf("  ambient light with GTAO: %.3f next to the box, %.3f away, %.3f on its top\n",
                double(ratio(on, near)), double(ratio(on, far)), double(ratio(on, top)));
    // The term at half resolution and its blur over 8 x 8 pixels spread the contact over this small image.
    CHECK(ratio(on, near) < 0.95f, "occluded next to the box: %.3f", double(ratio(on, near)));
    CHECK(std::abs(ratio(on, far) - 1.0f) < 0.03f && std::abs(ratio(on, top) - 1.0f) < 0.03f,
          "open ground and the box's top are not occluded: %.3f, %.3f", double(ratio(on, far)), double(ratio(on, top)));

    // Ray-traced occlusion asked for, with the screen-space fallbacks.
    settings.ambientOcclusion = AmbientOcclusion::RayTraced;
    settings.screenSpaceFallbacks = true;
    renderer->setSettings(settings);
    const std::vector<Rgba8> fallback = renderOnce(device, *renderer, scene, kTopView, *target);
    if (renderer->effects().ambientOcclusion == AmbientOcclusion::ScreenSpace) {
        CHECK(!device.caps().rayTracing, "ray tracing on the device, GTAO in the renderer");
        const ImageDiff d = compare(on, fallback);
        CHECK(d.mean == 0.0, "the fallback is the same GTAO: mean %.3f", d.mean);
        const bool named = std::ranges::any_of(renderer->fallbacks(), [](const std::string& line) {
            return line.starts_with("ray-traced ambient occlusion: ") && line.ends_with("; screen space (GTAO)");
        });
        CHECK(named, "Renderer::fallbacks names the screen-space fallback");
        return;
    }
    CHECK(renderer->effects().ambientOcclusion == AmbientOcclusion::RayTraced, "traced where the device can");
    std::printf("  ambient light with the rays: %.3f next to the box\n", double(ratio(fallback, near)));

    // GTAO with ray-traced sun shadows: alpha of the traced mask, the sun's visibility kept in its rgb.
    e.skyAmbient = e.groundAmbient = glm::vec3(0.25f);
    scene.setEnvironment(e);
    addSun(scene, kSunDown); // the box's shadow covers the ground from x 0.5 to 1.5 m
    RenderSettings traced = rayTraced(settings);
    traced.shadowCascades = 2; // 0 turns the sun's shadows off, the traced ones too
    traced.ambientOcclusion = AmbientOcclusion::None;
    renderer->setSettings(traced);
    const std::vector<Rgba8> sunOff = renderOnce(device, *renderer, scene, kTopView, *target);
    traced.ambientOcclusion = AmbientOcclusion::ScreenSpace;
    renderer->setSettings(traced);
    const std::vector<Rgba8> sunOn = renderOnce(device, *renderer, scene, kTopView, *target);
    CHECK(renderer->effects().sunShadows == SunShadows::RayTraced && renderer->stats().screenOcclusion &&
              renderer->stats().screenPrepassDraws == 0,
          "GTAO from the ray tracing prepass's depth (%u draws of its own)", renderer->stats().screenPrepassDraws);
    const glm::ivec2 shadow = pixelOf(kTopView, {1.2f, 0, 0}), lit = pixelOf(kTopView, {-3.0f, 0, 0});
    const float shadowed = sceneValue(at(sunOn, shadow)).g / sceneValue(at(sunOff, shadow)).g;
    const float open = sceneValue(at(sunOn, lit)).g / sceneValue(at(sunOff, lit)).g;
    const float nearSun = sceneValue(at(sunOn, near)).g / sceneValue(at(sunOff, near)).g;
    std::printf("  with traced sun shadows: shadow %.3f, open %.3f, next to the box %.3f of the frame without GTAO\n",
                double(shadowed), double(open), double(nearSun));
    CHECK(sum(at(sunOn, shadow)) * 10 < sum(at(sunOn, lit)) * 7 && shadowed < 1.03f,
          "the traced shadow stays: %d vs lit %d, %.3f of the frame without GTAO", sum(at(sunOn, shadow)),
          sum(at(sunOn, lit)), double(shadowed));
    CHECK(std::abs(open - 1.0f) < 0.03f && nearSun < 0.95f, "open ground %.3f, next to the box %.3f", double(open),
          double(nearSun));
}

// GTAO's term is accumulated over frames with a noise that changes every frame: successive frames of a still camera
// settle, the occlusion stays where it belongs when the camera moves (the history is read where the camera's motion
// puts each surface), and a cut starts over with the image a first frame gives.
QUENCH_TEST(renderer_screen_space_occlusion_accumulates) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.ambientOcclusion = AmbientOcclusion::ScreenSpace;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().ambientOcclusion != AmbientOcclusion::ScreenSpace)
        QUENCH_SKIP("no depth buffer to sample: no screen-space ambient occlusion");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyAmbient = e.groundAmbient = glm::vec3(1.0f); // ambient light only
    scene.setEnvironment(e);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 1.0f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance({.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {0, 0.5f, 0})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());

    // A still camera: the change from one frame to the next shrinks as the history grows.
    std::vector<std::vector<Rgba8>> frames;
    for (int i = 0; i < 18; ++i) frames.push_back(renderOnce(device, *renderer, scene, kTopView, *target));
    const double early = compare(frames[0], frames[1]).mean, settled = compare(frames[16], frames[17]).mean;
    std::printf("  a still camera: frames 1 and 2 differ by %.3f levels, frames 17 and 18 by %.3f\n", early, settled);
    CHECK(early > 0.0, "the noise changes from frame to frame: %.3f", early);
    CHECK(settled < 0.5 * early && settled < 0.1, "the accumulated term settles: %.3f after %.3f", settled, early);

    // The camera a meter to the side: the occlusion is next to the box, not where the box was on the screen.
    const View moved = lookAt(glm::vec3(1.0f, 9.0f, 0), glm::vec3(1.0f, 0, 0), glm::vec3(0, 0, -1));
    const std::vector<Rgba8> after = renderOnce(device, *renderer, scene, moved, *target);
    View cut = moved;
    cut.cut = true;
    const std::vector<Rgba8> restarted = renderOnce(device, *renderer, scene, cut, *target);
    Result<Renderer> fresh = Renderer::create(device, settings);
    REQUIRE(fresh, "%s", fresh.error().c_str());
    const std::vector<Rgba8> first = renderOnce(device, *fresh, scene, moved, *target);
    CHECK(compare(restarted, first).mean == 0.0, "a cut starts over: mean %.3f from a first frame",
          compare(restarted, first).mean);
    settings.ambientOcclusion = AmbientOcclusion::None;
    renderer->setSettings(settings);
    const std::vector<Rgba8> off = renderOnce(device, *renderer, scene, moved, *target);
    const auto ratio = [&](const std::vector<Rgba8>& with, glm::vec3 p) {
        const glm::ivec2 pixel = pixelOf(moved, p);
        return sceneValue(at(with, pixel)).g / sceneValue(at(off, pixel)).g;
    };
    // Where the box's side was on the screen before the move, 1 m further along x in the world now.
    const glm::vec3 near(0.6f, 0, 0), was(1.6f, 0, 0), far(2.5f, 0, 0);
    std::printf("  after the move: %.3f next to the box (a first frame %.3f), %.3f where it was, %.3f away\n",
                double(ratio(after, near)), double(ratio(first, near)), double(ratio(after, was)),
                double(ratio(after, far)));
    CHECK(ratio(after, near) < 0.95f, "occluded next to the box: %.3f", double(ratio(after, near)));
    CHECK(std::abs(ratio(after, near) - ratio(first, near)) < 0.03f, "as much as in a first frame: %.3f, %.3f",
          double(ratio(after, near)), double(ratio(first, near)));
    CHECK(std::abs(ratio(after, was) - 1.0f) < 0.03f && std::abs(ratio(after, far) - 1.0f) < 0.03f,
          "no occlusion left behind: %.3f, %.3f", double(ratio(after, was)), double(ratio(after, far)));
}

// MetalFX at half the target's size: the upscaled frame is close to the one rendered at full size.
QUENCH_TEST(renderer_upscaling) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.antiAliasing = AntiAliasing::Taa;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.6f)));
    scene.addInstance({.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(0.3f, 0.5f, 0.3f, 1)})});
    scene.addInstance({.mesh = box,
                       .material = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.2f, 0.1f, 1.0f)}),
                       .transform = glm::translate(glm::mat4(1.0f), {0, 0.6f, 0})});
    addSun(scene, glm::vec3(-0.3f, -1.0f, -0.5f));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 2.0f, 4.0f), glm::vec3(0, 0.4f, 0));
    const auto settle = [&] {
        std::vector<Rgba8> pixels;
        for (int frame = 0; frame < 8; ++frame) pixels = renderOnce(device, *renderer, scene, view, *target);
        return pixels;
    };
    const std::vector<Rgba8> native = settle();
    for (const Upscaling upscaling : {Upscaling::Spatial, Upscaling::Temporal}) {
        const char* name = upscaling == Upscaling::Spatial ? "spatial" : "temporal";
        RenderSettings s = settings;
        s.renderScale = 0.5f;
        s.upscaling = upscaling;
        renderer->setSettings(s);
        if (renderer->effects().upscaling != upscaling) {
            CHECK(!(upscaling == Upscaling::Spatial ? device.caps().spatialUpscaling : device.caps().temporalUpscaling),
                  "%s upscaling on the device, bilinear in the renderer", name);
            continue;
        }
        const std::vector<Rgba8> scaled = settle();
        CHECK(renderer->stats().renderWidth == kSize / 2, "%s: render width %u", name, renderer->stats().renderWidth);
        const ImageDiff d = compare(native, scaled);
        std::printf("  %s at half size: mean %.2f, %.2f%% over 16\n", name, d.mean, d.over16 * 100.0);
        CHECK(d.mean < 4.0 && d.over16 < 0.12, "%s: mean %.2f, %.2f%% over 16", name, d.mean, d.over16 * 100.0);
    }
    if (renderer->effects().upscaling == Upscaling::Bilinear) QUENCH_SKIP("no upscaling on this device");
}

// ---------------------------------------------------------------- ray-traced lighting (native Metal backend)

namespace {

// Without gpu::Caps::rayTracing the traced lighting falls back to the sky's, named in Renderer::fallbacks.
bool lightingActive(gpu::Device& device, const Renderer& renderer, const char* fallback) {
    const ActiveEffects& e = renderer.effects();
    if (e.reflections == Reflections::RayTraced || e.indirectLight != IndirectLight::Sky || e.pathTracer ||
        e.localLightShadows > 0)
        return true;
    CHECK(!device.caps().rayTracing, "ray tracing on the device, not used for %s", fallback);
    CHECK(std::ranges::any_of(renderer.fallbacks(), [&](const std::string& l) { return l.starts_with(fallback); }),
          "Renderer::fallbacks names '%s'", fallback);
    return false;
}

} // namespace

// The path tracer's furnace: a white diffuse sphere under a uniform sky of radiance 1 sends back what reaches it (a
// convex shape's bounces see only the sky), so it disappears into the sky. A darker sphere means lost energy, a
// brighter one a sampling weight that adds it.
QUENCH_TEST(renderer_path_tracer_furnace) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.pathTracer = true;
    settings.pathBounces = 4;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "path tracer: ")) QUENCH_SKIP("no ray tracing: no path tracer");
    CHECK(renderer->effects().antiAliasing == AntiAliasing::None, "no TAA with the path tracer");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyZenith = e.skyHorizon = e.skyGround = glm::vec3(1.0f);
    e.fogColor = glm::vec3(1.0f / 0.85f); // skyRadiance's below-horizon blend
    scene.setEnvironment(e);
    const MeshId sphere = addMesh(scene, sphereMesh(1.0f));
    const InstanceId ball = scene.addInstance(
        {.mesh = sphere, .material = scene.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 1.0f})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 0, 3.5f), glm::vec3(0));
    const std::vector<Rgba8> pixels = settle(device, *renderer, scene, view, *target, 96);
    REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
    CHECK(renderer->stats().pathSamples == 96, "%u samples in the mean", renderer->stats().pathSamples);
    const float sky = sceneValue(at(pixels, {2, 2})).g;
    const auto mean = [&](glm::vec3 p) {
        const glm::ivec2 c = pixelOf(view, p);
        float v = 0.0f;
        for (int y = -1; y <= 1; ++y) v += sceneValue(at(pixels, c + glm::ivec2(0, y))).g / 3.0f;
        return v;
    };
    // The middle, half way out (n.v 0.76) and the pixel at the silhouette (n.v 0.37 to 0).
    const float middle = mean({0, 0, 1}), half = mean({0.5f, 0, 0.866f}), rim = mean({0.8f, 0, 0.6f});
    std::printf("  sky %.3f, sphere middle %.3f, half way %.3f, at the silhouette %.3f\n", double(sky), double(middle),
                double(half), double(rim));
    CHECK(std::abs(sky - 1.0f) < 0.03f, "the sky is 1: %.3f", double(sky));
    // The standard surface's BRDF ((1 - F) Lambert + single-scattering GGX, as in the raster path) loses a few
    // percent; toward grazing views Fresnel takes more from the diffuse term than the GGX lobe gives back.
    CHECK(middle > 0.94f && middle < 1.03f && half > 0.94f && half < 1.03f, "the sphere is the sky: %.3f, %.3f",
          double(middle), double(half));
    CHECK(rim > 0.75f && rim < 1.03f, "the silhouette: %.3f", double(rim));

    // A change of the scene starts the mean again.
    scene.setTransform(ball, glm::translate(glm::mat4(1.0f), {0.01f, 0, 0}));
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().pathSamples == 1, "restarted: %u samples", renderer->stats().pathSamples);

    // So does a new pose of a skinned mesh (behind the camera); the same pose set again does not.
    const MeshData plane = planeMesh(glm::vec2(0.5f));
    const std::vector<SkinVertex> skin(plane.vertices.size());
    Result<MeshId> skinned = scene.addMesh({plane.vertices, plane.indices, "skinned panel", skin, 1});
    REQUIRE(skinned, "%s", skinned.error().c_str());
    const InstanceId panel = scene.addInstance({.mesh = *skinned,
                                                .material = scene.addMaterial({.baseColor = glm::vec4(1.0f)}),
                                                .transform = glm::translate(glm::mat4(1.0f), {0, 0, 6.0f})});
    std::array<glm::mat4, 1> pose{glm::mat4(1.0f)};
    for (int frame = 0; frame < 3; ++frame) {
        scene.setJointPalette(panel, pose, frame == 0);
        renderOnce(device, *renderer, scene, view, *target);
    }
    CHECK(renderer->stats().pathSamples == 3, "the same pose kept: %u samples", renderer->stats().pathSamples);
    pose[0] = glm::translate(glm::mat4(1.0f), {0, 0.1f, 0});
    scene.setJointPalette(panel, pose);
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().pathSamples == 1, "a new pose restarted: %u samples", renderer->stats().pathSamples);
}

// A projected mark, like the shadow of a distant tree, is drawn but absent from the ray scene.
// Half the red light of the mark and half the blue light of the floor reach the eye beside the panel.
QUENCH_TEST(renderer_path_tracer_surface_marks) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.pathTracer = true;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "path tracer: ")) QUENCH_SKIP("no ray tracing: no path tracer");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MaterialId dark = scene.addMaterial({.baseColor = {0, 0, 0, 1}, .emissive = {0, 0, 0.16f}});
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(6.0f))), .material = dark});
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(0.5f))), .material = dark, .transform = kPanelPlace});
    const MaterialId red = scene.addMaterial(
        {.baseColor = {0, 0, 0, 0.5f}, .emissive = {1, 0, 0}, .blend = BlendMode::AlphaBlend, .onSurface = true});
    const InstanceId mark = scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(2.0f))),
                                               .material = red,
                                               .transform = glm::translate(glm::mat4(1), {0, 0.02f, 0}),
                                               .rayTraced = false});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    auto pixels = settle(device, *renderer, scene, kTopView, *target, 3);
    REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
    const auto sample = [&](float x) { return sceneValue(at(pixels, pixelOf(kTopView, {x, 0, 0}))); };
    const glm::vec3 lit = sample(1.2f);
    CHECK(std::abs(lit.r - 0.5f) < 0.02f && std::abs(lit.b - 0.08f) < 0.02f, "mark: %.3f red, %.3f blue", double(lit.r),
          double(lit.b));
    CHECK(sample(0).r < 0.01f && sample(3).r < 0.01f, "the panel and the bare floor stay clear");
    CHECK(renderer->stats().pathSamples == 3, "the mark stays in the mean");
    scene.setMaterial(
        red, {.baseColor = {0, 0, 0, 0.25f}, .emissive = {1, 0, 0}, .blend = BlendMode::AlphaBlend, .onSurface = true});
    pixels = settle(device, *renderer, scene, kTopView, *target, 2);
    REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
    CHECK(renderer->stats().pathSamples == 2 && std::abs(sample(1.2f).r - 0.25f) < 0.02f,
          "changing coverage restarts the mean");
    scene.setVisible(mark, false);
    pixels = renderOnce(device, *renderer, scene, kTopView, *target);
    REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
    CHECK(renderer->stats().pathSamples == 1, "hiding the mark restarts the mean");
    CHECK(sample(1.2f).r < 0.01f && std::abs(sample(1.2f).b - 0.16f) < 0.02f, "the bare floor returns");
}

// Ray-traced reflections on a mirror floor: the image of an emissive box (its emissive texture through the hit
// texture arrays) where the sky's reflection was.
QUENCH_TEST(renderer_ray_traced_reflections) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.reflections = Reflections::RayTraced;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "ray-traced reflections: ")) QUENCH_SKIP("no ray tracing: sky reflections");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyZenith = e.skyHorizon = glm::vec3(0.1f, 0.2f, 0.8f);
    scene.setEnvironment(e);
    const MeshId floor = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    scene.addInstance(
        {.mesh = floor,
         .material = scene.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 0.05f, .metallic = 1.0f})});
    std::vector<std::byte> red(4 * 4 * 4);
    for (std::size_t i = 0; i < red.size(); i += 4) red[i] = red[i + 3] = std::byte{255};
    Result<TextureId> texture = scene.addTexture({.width = 4, .height = 4, .pixels = red, .mipmaps = false});
    REQUIRE(texture, "%s", texture.error().c_str());
    MaterialDesc glow{.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), .emissive = glm::vec3(4.0f)};
    glow.textures[3] = *texture;
    scene.addInstance({.mesh = box,
                       .material = scene.addMaterial(glow),
                       .transform = glm::translate(glm::mat4(1.0f), {0, 1.0f, -2.0f})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 1.0f, 3.0f), glm::vec3(0, 0, -1.0f));
    // The mirror image of the box's middle, and floor that reflects the sky.
    const glm::ivec2 image = pixelOf(view, {0, -1.0f, -2.0f}), open = pixelOf(view, {2.5f, -1.0f, -2.0f});
    const std::vector<Rgba8> traced = settle(device, *renderer, scene, view, *target, 8);
    REQUIRE(traced.size() == kSize * kSize, "%zu pixels", traced.size());
    CHECK(renderer->stats().hitTextures == 1, "%u textures in the hit arrays", renderer->stats().hitTextures);
    settings.reflections = Reflections::Sky;
    renderer->setSettings(settings);
    const std::vector<Rgba8> sky = settle(device, *renderer, scene, view, *target, 2);
    const Rgba8 t = at(traced, image), s = at(sky, image), o = at(traced, open);
    std::printf("  mirror image %d %d %d (sky reflections %d %d %d), open floor %d %d %d\n", t.r, t.g, t.b, s.r, s.g,
                s.b, o.r, o.g, o.b);
    CHECK(t.r > 150 && t.r > t.b * 2, "the box's red in the mirror: %d %d %d", t.r, t.g, t.b);
    CHECK(s.b > s.r, "without traced reflections the sky's: %d %d %d", s.r, s.g, s.b);
    CHECK(o.b > o.r && std::abs(sum(o) - sum(at(sky, open))) < 24, "the open floor reflects the sky in both: %d vs %d",
          sum(o), sum(at(sky, open)));
    // Within its range the same image, beyond it the sky's, and nothing traced with no surface in reach.
    const auto ranged = [&](float range, const View& from) {
        settings.reflections = Reflections::RayTraced;
        settings.reflectionRange = range;
        renderer->setSettings(settings);
        return settle(device, *renderer, scene, from, *target, 8);
    };
    const Rgba8 within = at(ranged(60.0f, view), image);
    CHECK(!renderer->stats().raysIdle, "the floor lies in reach");
    const Rgba8 beyond = at(ranged(2.0f, view), image);
    ranged(20.0f, lookAt(glm::vec3(0, 60.0f, 0), glm::vec3(0), glm::vec3(0, 0, -1)));
    std::printf("  range 60 m %d %d %d, 2 m %d %d %d\n", within.r, within.g, within.b, beyond.r, beyond.g, beyond.b);
    CHECK(std::abs(within.r - t.r) < 12 && std::abs(within.b - t.b) < 12, "a range beyond the floor changes nothing");
    CHECK(std::abs(beyond.r - s.r) < 12 && std::abs(beyond.b - s.b) < 12, "beyond the range the sky's reflection");
    CHECK(renderer->stats().raysIdle, "nothing in reach from 60 m above");
}

// With a history half of the 2 x 2 blocks of a lacquered surface wait a frame for their mirror ray: the image has no
// holes, and it is the one of the first frame, where every pixel was traced.
QUENCH_TEST(renderer_mirror_rays_in_turns) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.reflections = Reflections::RayTraced;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "ray-traced reflections: ")) QUENCH_SKIP("no ray tracing: sky reflections");
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(20.0f))),
                       .material = scene.addMaterial({.baseColor = {0, 0, 0, 1},
                                                      .roughness = 1.0f,
                                                      .clearCoat = 1.0f,
                                                      .clearCoatRoughness = 0.03f,
                                                      .clearCoatReflectance = 0.5f})});
    scene.addInstance({.mesh = addMesh(scene, boxMesh({3.0f, 2.0f, 0.5f})),
                       .material = scene.addMaterial({.baseColor = {0, 0, 0, 1}, .emissive = {2, 0, 0}}),
                       .transform = glm::translate(glm::mat4(1.0f), {0, 2.0f, -4.0f})});
    const View view = lookAt({0, 1.5f, 3.0f}, {0, 0, -1.0f});
    const std::vector<Rgba8> first = renderOnce(device, *renderer, scene, view, *target);
    const glm::ivec2 image = pixelOf(view, {0, -2.0f, -4.0f});
    int worst = 0, darkest = 255;
    for (int frame = 0; frame < 12; ++frame) {
        const std::vector<Rgba8> now = renderOnce(device, *renderer, scene, view, *target);
        for (int y = -3; y <= 3; ++y)
            for (int x = -6; x <= 6; ++x) {
                const Rgba8 a = at(now, image + glm::ivec2(x, y)), b = at(first, image + glm::ivec2(x, y));
                worst = std::max(worst, std::abs(int(a.r) - int(b.r)));
                darkest = std::min(darkest, int(a.r));
            }
    }
    std::printf("  image %d, at least %d over 12 frames, at most %d levels off\n", at(first, image).r, darkest, worst);
    CHECK(at(first, image).r > 100, "the box in the lacquer: %d", at(first, image).r);
    CHECK(worst < 10, "a block without a ray of its own is %d levels off", worst);
}

// A luminous surface with no matching Light in a black room. A white floor can turn red only
// through the material's radiance. Repeat the test in a translated, rotated frame and after a cut.
QUENCH_TEST(renderer_diffuse_gather) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.indirectLight = IndirectLight::ScreenSpace;
    settings.screenBounceRadius = 2.4f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().indirectLight != IndirectLight::ScreenSpace)
        QUENCH_SKIP("no depth sampling or half-float targets");

    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const auto floor =
        scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(7.0f))),
                           .material = scene.addMaterial({.baseColor = glm::vec4(0.9f), .roughness = 1})});
    const auto panel = scene.addInstance(
        {.mesh = addMesh(scene, boxMesh(glm::vec3(0.6f))),
         .material = scene.addMaterial({.baseColor = glm::vec4(0, 0, 0, 1), .emissive = glm::vec3(3.0f, 0, 0)})});
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View camera = lookAt({0, 1.65f, 3.2f}, {0, 0.18f, 0.3f});
    const glm::ivec2 near = pixelOf(camera, {0, 0, 0.88f}), far = pixelOf(camera, {1.8f, 0, -0.5f});
    const auto move = [&](const glm::mat4& t) {
        scene.setTransform(floor, t);
        scene.setTransform(panel, glm::translate(t, {0, 0.60f, -0.28f}));
        View eye = camera;
        eye.view = camera.view * glm::inverse(t);
        eye.indirectFrame = t;
        eye.probeCenter = glm::vec3(t * glm::vec4(0, .5f, 0, 1));
        return eye;
    };
    View view = move(glm::mat4(1));
    const auto first = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(first.size() == kSize * kSize, "%zu pixels", first.size());
    CHECK(!renderer->stats().screenIndirect && renderer->stats().screenPrepassDraws > 0,
          "first frame should only remember geometry and radiance");
    const auto steady = settle(device, *renderer, scene, view, *target, 16);
    REQUIRE(steady.size() == first.size(), "%zu pixels", steady.size());
    CHECK(renderer->stats().screenIndirect && renderer->stats().probes == 0, "missing screen-only gather");
    const Rgba8 a = at(steady, near), b = at(steady, far);
    std::printf("  gather near (%d %d %d), far (%d %d %d), cold %d\n", a.r, a.g, a.b, b.r, b.g, b.b, at(first, near).r);
    CHECK(a.r > at(first, near).r + 25 && a.r > a.g + 25 && a.r > a.b + 25, "missing red bounce");
    CHECK(a.r > b.r + 10, "light does not fall off with distance");
    view = move(glm::rotate(glm::translate(glm::mat4(1), {.56f, .32f, 0}), .21f, {0, 1, 0}));
    const auto moving = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().screenIndirect && std::abs(int(at(moving, near).r) - int(a.r)) < 32,
          "light did not follow the rigid frame: %d vs %d", at(moving, near).r, a.r);
    scene.setVisible(panel, false);
    view.cut = true;
    const auto cut = renderOnce(device, *renderer, scene, view, *target);
    CHECK(!renderer->stats().screenIndirect && sum(at(cut, near)) < 6, "retained an old bounce on a cut");
    view.cut = false;
    const auto clean = settle(device, *renderer, scene, view, *target, 3);
    CHECK(sum(at(clean, near)) < 6, "retained radiance of missing panel");
    scene.setVisible(panel, true);

    settings.indirectRange = .8f;
    renderer->setSettings(settings);
    const auto limited = settle(device, *renderer, scene, view, *target, 12);
    CHECK(sum(at(limited, near)) < 6, "gather escaped range: %d", sum(at(limited, near)));
    // A neighbouring effect may require the full depth even when the gather is range limited.
    settings.ambientOcclusion = AmbientOcclusion::ScreenSpace;
    renderer->setSettings(settings);
    const auto shared = settle(device, *renderer, scene, view, *target, 4);
    CHECK(renderer->stats().screenOcclusion && sum(at(shared, near)) < 6, "shared depth expanded the gather");
    // An unbounded screen effect needs both objects, even when the gather alone would cull the panel.
    // Once both supports are finite only the large plane reaches the camera sphere.
    settings.screenBounceRadius = .25f;
    settings.occlusionRadius = .25f;
    settings.reflections = Reflections::ScreenSpace;
    renderer->setSettings(settings);
    settle(device, *renderer, scene, view, *target, 3);
    const auto fullDraws = renderer->stats().screenPrepassDraws;
    settings.screenSpaceRange = .8f;
    renderer->setSettings(settings);
    settle(device, *renderer, scene, view, *target, 3);
    CHECK(fullDraws == 2 && renderer->stats().screenPrepassDraws == 1, "full %u local %u prepass draws", fullDraws,
          renderer->stats().screenPrepassDraws);
    settings.indirectRange = 0;
    settings.screenBounceRadius = 2.4f;
    renderer->setSettings(settings);
    const auto wide = settle(device, *renderer, scene, view, *target, 12);
    CHECK(renderer->stats().screenPrepassDraws == fullDraws && at(wide, near).r >= 25,
          "local AO removed a hit from unbounded GI");
    settings.screenSpaceRange = 0;
    settings.indirectLight = IndirectLight::Hybrid;
    settings.probeSpacing = .42f;
    settings.probeRelocation = true;
    settings.probeClassification = true;
    settings.probeUpdatePeriod = 4;
    settings.reflections = Reflections::ScreenSpace;
    settings.ambientOcclusion = AmbientOcclusion::ScreenSpace;
    renderer->setSettings(settings);
    const bool hybrid = renderer->effects().indirectLight == IndirectLight::Hybrid;
    view = move(glm::rotate(glm::translate(glm::mat4(1), {40, -7, -15}), 1.17f, {0, 1, 0}));
    const auto combined = settle(device, *renderer, scene, view, *target, 16);
    const auto& stats = renderer->stats();
    CHECK(stats.screenIndirect && stats.screenOcclusion && stats.screenReflections,
          "missing shared screen-space effects");
    CHECK(hybrid ? stats.probes == 512 : stats.probes == 0, "hybrid %d, probes %u", int(hybrid), stats.probes);
    CHECK(at(combined, near).r > at(combined, near).b + 20, "missing bounce with shared depth");
    settings.indirectLight = IndirectLight::Sky;
    renderer->setSettings(settings);
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(!renderer->stats().screenIndirect && renderer->stats().probes == 0, "gather survived disabling");
}

// A constant emitter fills the upper hemisphere above a diffuse floor. The moving
// grid ends halfway across the image. Renormalising the last probe to full strength
// until it drops out makes a silhouette inside a perfectly flat surface.
QUENCH_TEST(renderer_hybrid_edge) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.indirectLight = IndirectLight::Hybrid;
    settings.indirectRange = 4;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().indirectLight != IndirectLight::Hybrid) QUENCH_SKIP("requires tracing and a screen gather");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(12))),
                       .material = scene.addMaterial({.baseColor = glm::vec4(.8f), .roughness = 1})});
    scene.addInstance({.mesh = addMesh(scene, boxMesh({8, .05f, 8})),
                       .material = scene.addMaterial({.baseColor = glm::vec4(0, 0, 0, 1), .emissive = {.7f, 0, 0}}),
                       .transform = glm::translate(glm::mat4(1), {0, 1.65f, 0})});
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt({0, 1.5f, 0}, {0, 0, 0}, {0, 0, -1});
    view.indirectFrame = glm::mat4(1);
    for (const int cascades : {1, 2}) {
        // The coarsest spacing stays fixed as the inner cascade comes and goes.
        settings.probeCascades = cascades;
        settings.probeSpacing = .2f / float(cascades);
        renderer->setSettings(settings);
        view.probeCenter = glm::vec3(-1.51f, .25f, .05f);
        const auto image = settle(device, *renderer, scene, view, *target, 16);
        const auto red = [&](int x) { return int(at(image, {x, 32}).r); };
        const int inner = red(18), outer = red(46);
        int step = 0;
        for (int x = 18; x < 46; ++x) step = std::max(step, std::abs(red(x + 1) - red(x)));
        CHECK(inner > 80 && outer < 6, "%d cascades: expected probe light and sky, got %d and %d", cascades, inner,
              outer);
        CHECK(step * 4 < inner, "%d cascades: %d level jump from an interior of %d", cascades, step, inner);
        // A whole-cell boundary is now stationary. A half-cell crossing
        // advances the ring buffer. Neither should move the lighting edge.
        int flicker = 0;
        for (const float x : {-1.6f, -1.5f}) {
            view.probeCenter->x = x - .001f;
            const auto before = settle(device, *renderer, scene, view, *target, 8);
            view.probeCenter->x = x + .001f;
            const auto first = renderOnce(device, *renderer, scene, view, *target);
            const auto steady = settle(device, *renderer, scene, view, *target, 8);
            for (int i = 8; i < 56; ++i) {
                const int reference = int(at(before, {i, 32}).r);
                flicker = std::max(flicker, std::abs(int(at(first, {i, 32}).r) - reference));
                flicker = std::max(flicker, std::abs(int(at(steady, {i, 32}).r) - reference));
            }
        }
        std::printf("  %d cascades: peak spatial step %d, peak scroll step %d, centre %d, outside %d\n", cascades, step,
                    flicker, inner, outer);
        CHECK(flicker < 12, "%d cascades: edge jumped %d levels for a 2 mm scroll", cascades, flicker);
    }
}

// The light is entirely outside a downward-facing camera's frustum, even at its nearest
// corner. Only the probe rays can find it. Roll, yaw and translate the whole room and carry
// its irradiance field with it. An incorrectly world-aligned field goes black or samples sky.
QUENCH_TEST(renderer_hybrid_offscreen) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.indirectLight = IndirectLight::Hybrid;
    settings.indirectRange = 4;
    settings.screenBounceRadius = 1.8f;
    settings.probeSpacing = .28f;
    settings.probeRelocation = true;
    settings.probeClassification = true;
    settings.probeUpdatePeriod = 4;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().indirectLight != IndirectLight::Hybrid) QUENCH_SKIP("requires tracing and a screen gather");

    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const auto floor =
        scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(4.0f))),
                           .material = scene.addMaterial({.baseColor = glm::vec4(.8f), .roughness = 1})});
    const auto wall =
        scene.addInstance({.mesh = addMesh(scene, boxMesh({.32f, .56f, .76f})),
                           .material = scene.addMaterial({.baseColor = glm::vec4(0, 0, 0, 1), .emissive = {3, 0, 0}})});
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View camera = lookAt({0, 1.35f, 0}, {0, 0, 0}, {0, 0, -1});
    const auto near = pixelOf(camera, {.36f, 0, 0});
    const auto far = pixelOf(camera, {-.52f, 0, 0});
    REQUIRE(pixelOf(camera, {1.25f - .32f, 0, 0}).x > int(kSize), "emitter visible");
    const auto move = [&](const glm::mat4& t) {
        scene.setTransform(floor, t);
        scene.setTransform(wall, glm::translate(t, {1.25f, .56f, 0}));
        View eye = camera;
        eye.view = camera.view * glm::inverse(t);
        eye.indirectFrame = t;
        eye.probeCenter = glm::vec3(t * glm::vec4(0, .5f, 0, 1));
        return eye;
    };
    View view = move(glm::mat4(1));
    const auto initial = settle(device, *renderer, scene, view, *target, 24);
    const auto a = at(initial, near), b = at(initial, far);
    CHECK(a.r > 28 && a.r > a.g + 25 && a.r > a.b + 25 && a.r > b.r + 10,
          "missing indirect lighting from a hidden wall");
    const auto t =
        glm::rotate(glm::rotate(glm::translate(glm::mat4(1), {50, -6, 67}), 1.23f, {0, 1, 0}), -.37f, {0, 0, 1});
    view = move(t);
    const auto first = at(renderOnce(device, *renderer, scene, view, *target), near);
    const auto steady = at(settle(device, *renderer, scene, view, *target, 24), near);
    CHECK(renderer->stats().screenIndirect && renderer->stats().probes == 512, "lost moving grid");
    CHECK(std::abs(int(a.r) - int(first.r)) < 22 && std::abs(int(a.r) - int(steady.r)) < 22,
          "lighting shifted in a rigid frame");
    settings.indirectLight = IndirectLight::ScreenSpace;
    renderer->setSettings(settings);
    const auto plain = at(settle(device, *renderer, scene, view, *target, 8), near);
    CHECK(sum(plain) < 6, "found offscreen source with no tracing");
    std::printf("  hidden panel, near %d %d %d, far %d, moving %d, steady %d, screen only %d\n", a.r, a.g, a.b, b.r,
                first.r, steady.r, plain.r);
}

// Screen-space reflections on every backend, on the mirror floor of the traced ones: from the second frame (the first
// keeps its image for the next one's hits) the emissive box's mirror image where the sky's reflection was, from a
// prepass of their own. With screenSpaceFallbacks they replace ray-traced reflections where the device cannot trace;
// where it can, asked for beside traced sun shadows, they read the ray tracing prepass's depth and G-buffer.
QUENCH_TEST(renderer_screen_space_reflections) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.reflections = Reflections::ScreenSpace;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().reflections != Reflections::ScreenSpace)
        QUENCH_SKIP("no depth buffer to sample: sky reflections");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyZenith = e.skyHorizon = glm::vec3(0.1f, 0.2f, 0.8f);
    scene.setEnvironment(e);
    scene.addInstance(
        {.mesh = addMesh(scene, planeMesh(glm::vec2(10.0f))),
         .material = scene.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 0.05f, .metallic = 1.0f})});
    scene.addInstance({.mesh = addMesh(scene, boxMesh(glm::vec3(0.5f))),
                       .material = scene.addMaterial(
                           {.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), .emissive = glm::vec3(4.0f, 0.0f, 0.0f)}),
                       .transform = glm::translate(glm::mat4(1.0f), {0, 1.0f, -2.0f})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 1.0f, 3.0f), glm::vec3(0, 0, -1.0f));
    const glm::ivec2 image = pixelOf(view, {0, -1.0f, -2.0f}), open = pixelOf(view, {2.5f, -1.0f, -2.0f});
    const std::vector<Rgba8> first = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(first.size() == kSize * kSize, "%zu pixels", first.size());
    CHECK(!renderer->stats().screenReflections && renderer->stats().screenPrepassDraws == 0,
          "the first frame only keeps its image (%u prepass draws)", renderer->stats().screenPrepassDraws);
    const std::vector<Rgba8> reflected = renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().screenReflections && renderer->stats().screenPrepassDraws > 0,
          "the reflections ran after a prepass of %u draws", renderer->stats().screenPrepassDraws);
    const Rgba8 t = at(reflected, image), f = at(first, image), o = at(reflected, open);
    std::printf("  mirror image %d %d %d (first frame %d %d %d), open floor %d %d %d\n", t.r, t.g, t.b, f.r, f.g, f.b,
                o.r, o.g, o.b);
    CHECK(t.r > 150 && t.r > t.b * 2, "the box's red in the mirror: %d %d %d", t.r, t.g, t.b);
    CHECK(f.b > f.r, "the first frame reflects the sky: %d %d %d", f.r, f.g, f.b);
    CHECK(o.b > o.r && std::abs(sum(o) - sum(at(first, open))) < 24,
          "the open floor reflects the sky in both: %d vs %d", sum(o), sum(at(first, open)));

    // Ray-traced reflections asked for, with the screen-space fallbacks.
    settings.reflections = Reflections::RayTraced;
    settings.screenSpaceFallbacks = true;
    renderer->setSettings(settings);
    const std::vector<Rgba8> fallback = settle(device, *renderer, scene, view, *target, 2);
    if (renderer->effects().reflections == Reflections::ScreenSpace) {
        CHECK(!device.caps().rayTracing, "ray tracing on the device, screen-space reflections in the renderer");
        const ImageDiff d = compare(reflected, fallback);
        CHECK(d.mean < 0.1, "the fallback is the same reflections: mean %.3f", d.mean);
        const bool named = std::ranges::any_of(renderer->fallbacks(), [](const std::string& line) {
            return line.starts_with("ray-traced reflections: ") && line.ends_with("; screen space (SSR)");
        });
        CHECK(named, "Renderer::fallbacks names the screen-space fallback");
        return;
    }
    CHECK(renderer->effects().reflections == Reflections::RayTraced, "traced where the device can");

    // Screen-space reflections with ray-traced sun shadows: the ray tracing prepass writes the G-buffer for them.
    RenderSettings traced = rayTraced(settings);
    traced.shadowCascades = 2; // 0 turns the sun's shadows off, the traced ones too
    traced.reflections = Reflections::ScreenSpace;
    addSun(scene, kSunDown);
    renderer->setSettings(traced);
    const std::vector<Rgba8> withRays = settle(device, *renderer, scene, view, *target, 2);
    CHECK(renderer->effects().sunShadows == SunShadows::RayTraced && renderer->stats().screenReflections &&
              renderer->stats().screenPrepassDraws == 0,
          "the reflections from the ray tracing prepass (%u draws of their own)", renderer->stats().screenPrepassDraws);
    const Rgba8 r = at(withRays, image);
    std::printf("  with traced sun shadows: mirror image %d %d %d\n", r.r, r.g, r.b);
    CHECK(r.r > 150 && r.r > r.b * 2, "the box's red in the mirror: %d %d %d", r.r, r.g, r.b);
}

// Normal maps in ray hits and in the path tracer: two walls under a sun from the upper right, the right one with a
// normal map that turns its normal toward +u and +v (the light), over a mirror floor. The mapped wall's gain over the
// plain one is the raster's on the walls, in their mirror images (traced reflections) and in the path tracer. A wrong
// tangent or bitangent sign in the hits turns the normal away from the light instead.
QUENCH_TEST(renderer_ray_hits_read_normal_maps) {
    QUENCH_GPU_DEVICE(device);
    for (bool compact : {false, true}) {
        if (compact && !device.caps().indexedCommandLists) continue;
        RenderSettings settings = plainSettings();
        settings.reflections = Reflections::RayTraced;
        Result<Renderer> renderer = Renderer::create(device, settings);
        REQUIRE(renderer, "%s", renderer.error().c_str());
        if (!lightingActive(device, *renderer, "ray-traced reflections: "))
            QUENCH_SKIP("no ray tracing: sky reflections");
        Scene scene(device, compact);
        scene.setEnvironment(sunOnly());
        addSun(scene, -glm::normalize(glm::vec3(1.0f, 1.0f, 0.3f)));
        const InstanceId floor = scene.addInstance(
            {.mesh = addMesh(scene, planeMesh(glm::vec2(10.0f))),
             .material = scene.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 0.05f, .metallic = 1.0f})});
        // (0.5, 0.5, 0.707) in the tangent frame; the plane's +u is +x, its -v (the map's +y) +y once stood up.
        std::vector<std::byte> tilted(4 * 4 * 4);
        for (std::size_t i = 0; i < tilted.size(); i += 4) {
            tilted[i] = tilted[i + 1] = std::byte{191};
            tilted[i + 2] = std::byte{218};
            tilted[i + 3] = std::byte{255};
        }
        Result<TextureId> normalMap =
            scene.addTexture({.width = 4, .height = 4, .pixels = tilted, .srgb = false, .mipmaps = false});
        REQUIRE(normalMap, "%s", normalMap.error().c_str());
        MaterialDesc wall{.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .roughness = 1.0f};
        const MeshId panel = addMesh(scene, planeMesh(glm::vec2(0.5f)));
        const glm::mat4 standUp = glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1, 0, 0));
        scene.addInstance({.mesh = panel,
                           .material = scene.addMaterial(wall),
                           .transform = glm::translate(glm::mat4(1.0f), {-0.7f, 1.2f, -2.0f}) * standUp});
        wall.textures[2] = *normalMap;
        scene.addInstance({.mesh = panel,
                           .material = scene.addMaterial(wall),
                           .transform = glm::translate(glm::mat4(1.0f), {0.7f, 1.2f, -2.0f}) * standUp});
        Result<gpu::Texture> target = makeTarget(device);
        REQUIRE(target, "%s", target.error().c_str());
        const View view = lookAt(glm::vec3(0, 1.0f, 3.0f), glm::vec3(0, 0.3f, -2.0f));
        const auto mean = [&](const std::vector<Rgba8>& pixels, glm::vec3 p) {
            const glm::ivec2 c = pixelOf(view, p);
            float v = 0.0f;
            for (int y = -1; y <= 1; ++y)
                for (int x = -1; x <= 1; ++x) v += sceneValue(at(pixels, c + glm::ivec2(x, y))).g / 9.0f;
            return v;
        };
        const auto gain = [&](const std::vector<Rgba8>& pixels, float y) {
            return mean(pixels, {0.7f, y, -2.0f}) / std::max(mean(pixels, {-0.7f, y, -2.0f}), 1e-3f);
        };
        const std::vector<Rgba8> traced = settle(device, *renderer, scene, view, *target, 8);
        REQUIRE(traced.size() == kSize * kSize, "%zu pixels", traced.size());
        CHECK(renderer->stats().hitTextures == 1, "%u textures in the hit arrays", renderer->stats().hitTextures);
        const float walls = gain(traced, 1.2f), mirrored = gain(traced, -1.2f);

        scene.removeInstance(floor);
        settings.pathTracer = true;
        renderer->setSettings(settings);
        const std::vector<Rgba8> path = settle(device, *renderer, scene, view, *target, 16);
        const float pathWalls = gain(path, 1.2f);
        std::printf("  mapped over plain: raster walls %.2f, their mirror images %.2f, path tracer %.2f\n",
                    double(walls), double(mirrored), double(pathWalls));
        // n.l 0.84 against 0.21 for the plain wall's.
        CHECK(walls > 3.0f && walls < 5.0f, "the raster's normal map: %.2f", double(walls));
        CHECK(std::abs(mirrored / walls - 1.0f) < 0.15f, "the mirror images: %.2f against %.2f", double(mirrored),
              double(walls));
        CHECK(std::abs(pathWalls / walls - 1.0f) < 0.15f, "the path tracer: %.2f against %.2f", double(pathWalls),
              double(walls));
    }
}

// A surface's own function in ray hits (quench_add_ray_hits): two boxes of the custom surface "flat" (green from its
// params, though the material's base color is red) over a mirror floor, the left one with its hits in the set. The
// mirror shows the left box green as the raster does, the right one red (the standard surface from the material's
// values); so does the path tracer.
QUENCH_TEST(renderer_ray_hits_run_surface_functions) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.reflections = Reflections::RayTraced;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    const SurfaceDesc flat{.vertexShader = shaders::render_test.find("surface_vs"),
                           .fragmentShader = shaders::render_test.find("surface_fs"),
                           .name = "flat"};
    SurfaceDesc withHits = flat;
    withHits.rayHitShaders = &shaders::render_test_hits;
    withHits.rayHit = 1;
    SurfaceDesc noTable = flat;
    noTable.rayHit = 1;
    CHECK(!renderer->addSurface(noTable), "rayHit without rayHitShaders is refused");
    Result<SurfaceId> hits = renderer->addSurface(withHits);
    Result<SurfaceId> plain = renderer->addSurface(flat);
    REQUIRE(hits && plain, "custom surfaces");
    SurfaceDesc otherSet = withHits;
    otherSet.rayHitShaders = &shaders::render_test;
    CHECK(!renderer->addSurface(otherSet), "a second set is refused");
    if (!lightingActive(device, *renderer, "ray-traced reflections: ")) QUENCH_SKIP("no ray tracing: sky reflections");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyZenith = e.skyHorizon = glm::vec3(0.1f, 0.1f, 0.1f);
    scene.setEnvironment(e);
    addSun(scene, -glm::normalize(glm::vec3(0.3f, 1.0f, 0.6f)));
    const InstanceId floor = scene.addInstance(
        {.mesh = addMesh(scene, planeMesh(glm::vec2(10.0f))),
         .material = scene.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 0.05f, .metallic = 1.0f})});
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.4f)));
    MaterialDesc red{.baseColor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), .roughness = 0.9f};
    red.params[0] = glm::vec4(0.0f, 3.0f, 0.0f, 0.0f);
    red.surface = *hits;
    scene.addInstance({.mesh = box,
                       .material = scene.addMaterial(red),
                       .transform = glm::translate(glm::mat4(1.0f), {-0.7f, 1.0f, -2.0f})});
    red.surface = *plain;
    scene.addInstance({.mesh = box,
                       .material = scene.addMaterial(red),
                       .transform = glm::translate(glm::mat4(1.0f), {0.7f, 1.0f, -2.0f})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 1.0f, 3.0f), glm::vec3(0, 0, -2.0f));
    const std::vector<Rgba8> traced = settle(device, *renderer, scene, view, *target, 8);
    REQUIRE(traced.size() == kSize * kSize, "%zu pixels", traced.size());
    CHECK(renderer->stats().rayHitSurfaces == 1, "%u instances shade their hits", renderer->stats().rayHitSurfaces);
    const Rgba8 left = at(traced, pixelOf(view, {-0.7f, 1.0f, -1.6f})),
                right = at(traced, pixelOf(view, {0.7f, 1.0f, -1.6f})),
                leftImage = at(traced, pixelOf(view, {-0.7f, -1.0f, -1.6f})),
                rightImage = at(traced, pixelOf(view, {0.7f, -1.0f, -1.6f}));

    scene.removeInstance(floor);
    settings.pathTracer = true;
    renderer->setSettings(settings);
    const std::vector<Rgba8> path = settle(device, *renderer, scene, view, *target, 16);
    const Rgba8 leftPath = at(path, pixelOf(view, {-0.7f, 1.0f, -1.6f})),
                rightPath = at(path, pixelOf(view, {0.7f, 1.0f, -1.6f}));
    std::printf("  raster %d %d %d | %d %d %d; mirror images %d %d %d | %d %d %d; path tracer %d %d %d | %d %d %d\n",
                left.r, left.g, left.b, right.r, right.g, right.b, leftImage.r, leftImage.g, leftImage.b, rightImage.r,
                rightImage.g, rightImage.b, leftPath.r, leftPath.g, leftPath.b, rightPath.r, rightPath.g, rightPath.b);
    CHECK(left.g > 150 && right.g > 150 && left.r < 40 && right.r < 40, "both boxes green in the raster");
    CHECK(leftImage.g > 150 && leftImage.g > leftImage.r * 2, "the left box's mirror image green: %d %d %d",
          leftImage.r, leftImage.g, leftImage.b);
    CHECK(rightImage.r > 60 && rightImage.r > rightImage.g * 2, "the right box's mirror image red: %d %d %d",
          rightImage.r, rightImage.g, rightImage.b);
    CHECK(leftPath.g > 150 && leftPath.g > leftPath.r * 2, "the left box green in the path tracer: %d %d %d",
          leftPath.r, leftPath.g, leftPath.b);
    CHECK(rightPath.r > 60 && rightPath.r > rightPath.g * 2, "the right box red in the path tracer: %d %d %d",
          rightPath.r, rightPath.g, rightPath.b);
}

// A point light beside a box: with ray-traced local light shadows the box shadows the ground behind it.
QUENCH_TEST(renderer_ray_traced_local_light_shadows) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.localLightShadows = 1;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "ray-traced local light shadows: "))
        QUENCH_SKIP("no ray tracing: unshadowed local lights");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.4f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.6f, 0.6f, 0.6f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance({.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {-0.75f, 1.5f, 0})});
    scene.addLight({.type = LightType::Point,
                    .color = glm::vec3(1.0f),
                    .intensity = 40.0f,
                    .position = {-1.5f, 3.0f, 0.0f},
                    .range = 12.0f});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // The light, the box and (0, 0, 0) are on a line; (-3, 0, 0), mirrored under the light, is in the open.
    const glm::ivec2 shadow = pixelOf(kTopView, {0.0f, 0, 0}), lit = pixelOf(kTopView, {-3.0f, 0, 0});
    const std::vector<Rgba8> traced = settle(device, *renderer, scene, kTopView, *target, 4);
    REQUIRE(traced.size() == kSize * kSize, "%zu pixels", traced.size());
    CHECK(renderer->stats().localShadowChanges == 0, "the light kept its channel: %u changes",
          renderer->stats().localShadowChanges);
    settings.localLightShadows = 0;
    renderer->setSettings(settings);
    const std::vector<Rgba8> open = settle(device, *renderer, scene, kTopView, *target, 2);
    settings.localLightShadows = 1;
    renderer->setSettings(settings);
    (void)renderOnce(device, *renderer, scene, kTopView, *target);
    CHECK(renderer->stats().localShadowChanges == 1, "the light took a free channel: %u changes",
          renderer->stats().localShadowChanges);
    std::printf("  behind the box %d (unshadowed %d), in the open %d (unshadowed %d)\n", sum(at(traced, shadow)),
                sum(at(open, shadow)), sum(at(traced, lit)), sum(at(open, lit)));
    CHECK(sum(at(traced, shadow)) * 4 < sum(at(traced, lit)), "shadowed behind the box: %d vs %d",
          sum(at(traced, shadow)), sum(at(traced, lit)));
    CHECK(std::abs(sum(at(open, shadow)) - sum(at(open, lit))) * 10 < sum(at(open, lit)),
          "unshadowed both are lit alike: %d vs %d", sum(at(open, shadow)), sum(at(open, lit)));
    CHECK(std::abs(sum(at(traced, lit)) - sum(at(open, lit))) * 20 < sum(at(open, lit)),
          "the open ground is as lit with shadows: %d vs %d", sum(at(traced, lit)), sum(at(open, lit)));
}

// Local light shadows without ray tracing: a point light low over the ground on the left (its +x, -y and -z maps each
// have a caster) and a tilted spot light on the right (one map, the second light's layers). Where rays run, the same
// shadows are traced, and the checks hold for them too.
QUENCH_TEST(renderer_local_light_shadow_maps) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.localLightShadows = 2;
    settings.localShadowMapSize = 512;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    const bool maps = renderer->effects().localShadowMaps > 0;
    std::printf("  %s\n", maps ? "shadow maps" : "ray traced");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(12.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.15f)));
    const MeshId plate = addMesh(scene, boxMesh(glm::vec3(0.15f, 0.01f, 0.15f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.6f, 0.6f, 0.6f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    const auto place = [&](MeshId mesh, glm::vec3 p) {
        scene.addInstance({.mesh = mesh, .material = grey, .transform = glm::translate(glm::mat4(1.0f), p)});
    };
    const glm::vec3 pointAt(-2.5f, 1.0f, 0.0f), spotAt(2.0f, 3.0f, 0.0f);
    const glm::vec3 spotDir = glm::normalize(glm::vec3(0.25f, -1.0f, 0.0f));
    // Each caster halfway between its light and the ground point it shadows.
    const glm::vec3 plusX(-1.0f, 0, 0), minusY(-2.5f, 0, 0.4f), minusZ(-2.5f, 0, -1.5f), spotted(2.75f, 0, 0.8f);
    place(box, 0.5f * (pointAt + plusX));
    place(plate, {-2.5f, 0.75f, 0.0f});
    place(box, 0.5f * (pointAt + minusZ));
    place(box, 0.5f * (spotAt + spotted));
    if (maps) {
        // Recessed fittings lie entirely before the near plane (35 and 50 mm). Clamping these casters onto
        // the near plane blacks out the open ground as well as the shadows of the four boxes above.
        const MeshId bezel = addMesh(scene, boxMesh(glm::vec3(0.012f, 0.002f, 0.012f)));
        place(bezel, pointAt + 0.016f * glm::normalize(glm::vec3(-1.5f, -1.0f, 0.0f)));
        place(bezel, spotAt + 0.024f * spotDir);
    }
    scene.addLight(
        {.type = LightType::Point, .color = glm::vec3(1.0f), .intensity = 10.0f, .position = pointAt, .range = 3.5f});
    scene.addLight({.type = LightType::Spot,
                    .color = glm::vec3(1.0f),
                    .intensity = 20.0f,
                    .position = spotAt,
                    .direction = spotDir,
                    .range = 5.0f,
                    .innerAngle = 0.35f,
                    .outerAngle = 0.45f});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());

    // The traced shadows settle over the temporal denoiser's history; the maps are there in the first frame.
    const std::vector<Rgba8> shadowed = settle(device, *renderer, scene, kTopView, *target, maps ? 1 : 8);
    REQUIRE(shadowed.size() == kSize * kSize, "%zu pixels", shadowed.size());
    const RenderStats stats = renderer->stats();
    if (maps) {
        CHECK(stats.localShadowLights == 2 && stats.localShadowMaps == 7, "2 lights, 7 maps: %u, %u",
              stats.localShadowLights, stats.localShadowMaps);
        CHECK(stats.localShadowInstances >= 4 && stats.localShadowDraws > 0, "casters drawn: %u instances, %u draws",
              stats.localShadowInstances, stats.localShadowDraws);
    }
    settings.localLightShadows = 0;
    renderer->setSettings(settings);
    const std::vector<Rgba8> open = settle(device, *renderer, scene, kTopView, *target, 2);
    CHECK(renderer->stats().localShadowMaps == 0, "no maps without local light shadows: %u",
          renderer->stats().localShadowMaps);

    const auto value = [](const std::vector<Rgba8>& pixels, glm::vec3 p) {
        return sum(at(pixels, pixelOf(kTopView, p)));
    };
    struct Spot {
        const char* name;
        glm::vec3 shadow, mirror; // the shadowed point and one lit alike without the caster
    };
    const Spot spots[] = {{"point +x", plusX, {-4.0f, 0, 0}},
                          {"point -y", minusY, minusY},
                          {"point -z", minusZ, {-2.5f, 0, 1.5f}},
                          {"spot", spotted, {2.75f, 0, -0.8f}}};
    for (const Spot& s : spots) {
        const int dark = value(shadowed, s.shadow), unshadowed = value(open, s.shadow);
        const int lit = value(shadowed, s.mirror), litOpen = value(open, s.mirror);
        std::printf("  %s: shadow %d (unshadowed %d)", s.name, dark, unshadowed);
        if (s.mirror != s.shadow) std::printf(", lit %d (unshadowed %d)", lit, litOpen);
        std::printf("\n");
        // The traced shadows of these small casters are blurred by the denoiser at this size: half as dark.
        CHECK(dark * (maps ? 4 : 2) < unshadowed, "%s: shadowed %d vs unshadowed %d", s.name, dark, unshadowed);
        if (s.mirror != s.shadow) {
            CHECK(std::abs(unshadowed - litOpen) * 10 < litOpen, "%s: lit alike without shadows: %d vs %d", s.name,
                  unshadowed, litOpen);
            CHECK(std::abs(lit - litOpen) * 20 < litOpen, "%s: the open ground as lit with shadows: %d vs %d", s.name,
                  lit, litOpen);
        }
    }
    if (!maps) return;
    // The open ground around the lights, near and far from them, on the edge of two of the point light's maps and in
    // the corner of three: no acne, no seams.
    int worst = 0;
    for (const glm::vec3 p : {glm::vec3(-3.5f, 0, -0.5f), glm::vec3(-4.2f, 0, 1.0f), glm::vec3(-1.5f, 0, 1.2f),
                              glm::vec3(-0.6f, 0, -1.0f), glm::vec3(-1.5f, 0, 0.9f), glm::vec3(-3.5f, 0, -1.0f),
                              glm::vec3(2.0f, 0, -0.2f), glm::vec3(3.6f, 0, -0.6f), glm::vec3(3.0f, 0, 1.3f)}) {
        const int a = value(shadowed, p), b = value(open, p);
        worst = std::max(worst, std::abs(a - b));
        CHECK(std::abs(a - b) * 20 <= b + 20, "open ground at (%.1f, %.1f): %d vs %d unshadowed", p.x, p.z, a, b);
    }
    std::printf("  open ground: largest difference %d\n", worst);

    // One light with shadows: the nearest by the distance from the camera to its range, here the spot light.
    settings.localLightShadows = 1;
    renderer->setSettings(settings);
    (void)renderOnce(device, *renderer, scene, kTopView, *target);
    CHECK(renderer->stats().localShadowLights == 1 && renderer->stats().localShadowMaps == 1,
          "the spot light's map only: %u lights, %u maps", renderer->stats().localShadowLights,
          renderer->stats().localShadowMaps);
    // Without a map size the lights are unshadowed, and the fallback says so.
    settings.localLightShadows = 2;
    settings.localShadowMapSize = 0;
    renderer->setSettings(settings);
    const std::vector<Rgba8> off = renderOnce(device, *renderer, scene, kTopView, *target);
    CHECK(renderer->stats().localShadowMaps == 0 && renderer->effects().localShadowMaps == 0, "no maps at size 0");
    CHECK(value(off, plusX) == value(open, plusX), "unshadowed at size 0: %d vs %d", value(off, plusX),
          value(open, plusX));
    bool named = false;
    for (const std::string& f : renderer->fallbacks()) named = named || f.ends_with("; unshadowed");
    CHECK(named, "the fallback names the unshadowed lights");
}

// A rail occupies a single column of a coarse spot map. Look at its shadow from below the rail. A filter
// with holes between its taps splits the shadow in two, with a bright line exactly where it should be darkest.
QUENCH_TEST(renderer_spot_shadow_footprint) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.localLightShadows = 1;
    settings.localShadowMapsOnly = true;
    settings.localShadowMapSize = 64;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!renderer->effects().localShadowMaps) QUENCH_SKIP("no shadow array");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.7f, 0.7f, 0.7f, 1.0f), .roughness = 1.0f});
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(12.0f))), .material = grey});
    const auto box = [&](glm::vec3 extent, glm::vec3 p) {
        scene.addInstance({.mesh = addMesh(scene, boxMesh(extent)),
                           .material = grey,
                           .transform = glm::translate(glm::mat4(1.0f), p)});
    };
    // A ground texel is about 12 cm wide. The rail is halfway between the light and floor.
    box({0.022f, 0.01f, 0.56f}, {0.031f, 2.0f, 0.0f});
    scene.addLight({.type = LightType::Spot,
                    .color = glm::vec3(1.0f),
                    .intensity = 24.0f,
                    .position = {0, 4, 0},
                    .direction = {0, -1, 0},
                    .range = 6.0f,
                    .innerAngle = 0.55f,
                    .outerAngle = std::atan(0.9f)});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt({0, 0.9f, 0}, {0, 0, 0}, {0, 0, -1});
    const auto under = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(under.size() == kSize * kSize && renderer->stats().localShadowMaps == 1, "one spot map");
    const auto sample = [&](float x) { return sum(at(under, pixelOf(view, {x, 0, 0}))); };
    const int left = sample(-0.062f), middle = sample(0.062f), right = sample(0.185f), open = sample(0.36f);
    CHECK(middle + 12 < std::min(left, right) && std::max(left, right) + 10 < open,
          "one dark centre with two softer shoulders: %d %d %d, open %d", left, middle, right, open);

    // From under a step 9 cm off the floor. A fixed normal offset can lift the receiver through the step.
    box({0.65f, 0.01f, 0.65f}, {0, 0.09f, 0});
    View close = lookAt({0, 0.05f, 0}, {0, 0, 0}, {0, 0, -1});
    close.nearPlane = 0.01f;
    const auto contact = renderOnce(device, *renderer, scene, close, *target);
    REQUIRE(contact.size() == kSize * kSize, "ground below the step");
    const int dark = sum(at(contact, {int(kSize / 2), int(kSize / 2)}));
    CHECK(dark * 4 < open, "the step shades the ground: %d, open %d", dark, open);
}

// Kilometres from the origin a world position is good to a fraction of a millimetre only, and near the end of a lamp's
// range its map turns that into centimetres of depth. A bare wall square to a lamp, where the light comes along the
// normal and the filter asks for the least offset, stays as bright there as without shadows.
QUENCH_TEST(renderer_local_shadows_far_from_origin) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.localLightShadows = 1;
    settings.localShadowMapsOnly = true;
    settings.localShadowMapSize = 1024;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!renderer->effects().localShadowMaps) QUENCH_SKIP("no shadow array");
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    for (const glm::vec3 place :
         {glm::vec3(0.0f), glm::vec3(1500.3f, 2.1f, -900.7f), glm::vec3(4100.3f, 2.1f, -3900.7f)})
        for (const float turn : {0.0f, 0.6f, 1.2f, 1.8f}) {
            const LightType type = turn == 0.0f ? LightType::Point : LightType::Spot;
            const glm::mat4 frame = glm::translate(glm::mat4(1.0f), place) *
                                    glm::rotate(glm::mat4(1.0f), turn, glm::vec3(0, 1, 0)) *
                                    glm::rotate(glm::mat4(1.0f), glm::half_pi<float>(), glm::vec3(0, 0, 1));
            const auto at = [&](glm::vec3 p) { return glm::vec3(frame * glm::vec4(p, 1.0f)); };
            Scene scene(device);
            scene.setEnvironment(sunOnly());
            const MaterialId grey =
                scene.addMaterial({.baseColor = glm::vec4(0.7f, 0.7f, 0.7f, 1.0f), .roughness = 1.0f});
            scene.addInstance(
                {.mesh = addMesh(scene, planeMesh(glm::vec2(12.0f))), .material = grey, .transform = frame});
            LightDesc lamp{.type = type,
                           .color = glm::vec3(1.0f),
                           .intensity = 260.0f,
                           .position = at({0.4f, 12.0f, 0.3f}),
                           .direction = -glm::vec3(frame[1]),
                           .range = 16.0f,
                           .innerAngle = 0.55f,
                           .outerAngle = 0.7f};
            const LightId id = scene.addLight(lamp);
            const View view = lookAt(at({0, 9, 0}), place, glm::vec3(frame[2]));
            const auto mapped = renderOnce(device, *renderer, scene, view, *target);
            REQUIRE(mapped.size() == kSize * kSize && renderer->stats().localShadowMaps > 0, "shadow maps");
            lamp.castsShadows = false;
            scene.setLight(id, lamp);
            const auto open = renderOnce(device, *renderer, scene, view, *target);
            REQUIRE(open.size() == mapped.size(), "the wall without shadows");
            int dark = 0, lit = 0;
            for (std::size_t i = 0; i < open.size(); ++i) {
                if (sum(open[i]) < 60) continue;
                ++lit;
                dark += sum(mapped[i]) < sum(open[i]) - 6;
            }
            std::printf("  %s turned %.1f at %.0f %.0f: %d of %d lit pixels darkened\n",
                        type == LightType::Point ? "point" : "spot", double(turn), double(place.x), double(place.z),
                        dark, lit);
            CHECK(lit > int(kSize * kSize / 4), "%d lit pixels", lit);
            CHECK(dark * 1000 <= lit, "the wall shades itself: %d of %d pixels", dark, lit);
        }
}

// Indirect light: the sun lights a red wall and the ground; the ground in front of the wall turns red with the probe
// grid and with traced indirect light, not with the sky's (zero) ambient light.
QUENCH_TEST(renderer_indirect_light_bounces) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.indirectLight = IndirectLight::Probes;
    settings.probeSpacing = 1.0f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "the probe grid: ")) QUENCH_SKIP("no ray tracing: the sky's ambient light");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId wall = addMesh(scene, boxMesh(glm::vec3(0.1f, 2.0f, 4.0f)));
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1), .roughness = 1})});
    scene.addInstance({.mesh = wall,
                       .material = scene.addMaterial({.baseColor = glm::vec4(0.9f, 0.05f, 0.05f, 1), .roughness = 1}),
                       .transform = glm::translate(glm::mat4(1.0f), {1.5f, 2.0f, 0})});
    // From the upper left: the wall's face toward -x and the ground in front of it are lit.
    addSun(scene, glm::normalize(glm::vec3(1.0f, -1.2f, 0.3f)));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // The top view is 9 m up, above the 8 probes of the grid's height: it centers the grid on the ground.
    View view = kTopView;
    view.probeCenter = glm::vec3(0.0f, 2.0f, 0.0f);
    const glm::ivec2 near = pixelOf(view, {1.0f, 0, 0}), far = pixelOf(view, {-3.5f, 0, 0});
    const auto redness = [](Rgba8 c) {
        const glm::vec3 v = sceneValue(c);
        return v.r / std::max(v.g, 1e-3f);
    };
    const std::vector<Rgba8> grid = settle(device, *renderer, scene, view, *target, 6);
    REQUIRE(grid.size() == kSize * kSize, "%zu pixels", grid.size());
    CHECK(renderer->stats().probes == 16 * 8 * 16, "%u probes", renderer->stats().probes);
    settings.indirectLight = IndirectLight::RayTraced;
    renderer->setSettings(settings);
    const std::vector<Rgba8> traced = settle(device, *renderer, scene, view, *target, 16);
    settings.indirectLight = IndirectLight::Sky;
    renderer->setSettings(settings);
    const std::vector<Rgba8> sky = settle(device, *renderer, scene, view, *target, 2);
    std::printf("  red / green next to the wall: probes %.3f, traced %.3f, sky %.3f; far from it %.3f %.3f %.3f\n",
                double(redness(at(grid, near))), double(redness(at(traced, near))), double(redness(at(sky, near))),
                double(redness(at(grid, far))), double(redness(at(traced, far))), double(redness(at(sky, far))));
    CHECK(std::abs(redness(at(sky, near)) - 1.0f) < 0.02f, "no bounce with the sky's light: %.3f",
          double(redness(at(sky, near))));
    CHECK(redness(at(grid, near)) > 1.05f && redness(at(traced, near)) > 1.05f,
          "red bounce light next to the wall: probes %.3f, traced %.3f", double(redness(at(grid, near))),
          double(redness(at(traced, near))));
    CHECK(redness(at(grid, near)) > redness(at(grid, far)) && redness(at(traced, near)) > redness(at(traced, far)),
          "more of it near the wall than far: %.3f > %.3f, %.3f > %.3f", double(redness(at(grid, near))),
          double(redness(at(grid, far))), double(redness(at(traced, near))), double(redness(at(traced, far))));
}

// A lamp's own mesh in the indirect light (rtShadeIndirect): a white panel with a point light of a 0.3 m source
// radius 0.12 m in front of it, over a dark ground, and no other light. The light lights the ground itself; the panel,
// centimetres from the light's centre, would take some 40 times the light of the ground a metre and a half away and,
// through the probe grid or the traced indirect light, light the ground over again (or, small, flash where a probe ray
// finds it). A ray of the indirect light finds the panel unlit by its lamp, and without its glow: the ground in front
// of it is lit as without the panel.
QUENCH_TEST(renderer_indirect_light_leaves_a_lamp_to_its_light) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.indirectLight = IndirectLight::Probes;
    settings.probeSpacing = 1.0f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "the probe grid: ")) QUENCH_SKIP("no ray tracing: the sky's ambient light");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(10.0f))),
                       .material = scene.addMaterial({.baseColor = glm::vec4(0.2f, 0.2f, 0.2f, 1), .roughness = 1})});
    const MaterialId white = scene.addMaterial({.baseColor = glm::vec4(0.9f, 0.9f, 0.9f, 1), .roughness = 1});
    const InstanceId panel = scene.addInstance({.mesh = addMesh(scene, boxMesh(glm::vec3(0.02f, 0.3f, 0.3f))),
                                                .material = white,
                                                .transform = glm::translate(glm::mat4(1.0f), {0.0f, 1.0f, 0})});
    scene.addLight({.type = LightType::Point,
                    .color = glm::vec3(1.0f),
                    .intensity = 4.0f,
                    .position = {-0.14f, 1.0f, 0.0f},
                    .range = 6.0f,
                    .castsShadows = false,
                    .sourceRadius = 0.3f});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = kTopView;
    view.probeCenter = glm::vec3(0.0f, 2.0f, 0.0f);
    const glm::ivec2 front = pixelOf(view, {-1.2f, 0, 0});
    // Each case from a cut: no history of the case before it in the grid or the denoiser.
    const auto ground = [&](IndirectLight indirect, int frames) {
        settings.indirectLight = indirect;
        renderer->setSettings(settings);
        View cut = view;
        cut.cut = true;
        (void)renderOnce(device, *renderer, scene, cut, *target);
        return sceneValue(at(settle(device, *renderer, scene, view, *target, frames), front)).g;
    };
    struct Case {
        const char* name;
        IndirectLight indirect;
        int frames;
    };
    for (const Case c : {Case{"probes", IndirectLight::Probes, 6}, Case{"traced", IndirectLight::RayTraced, 16}}) {
        scene.setMaterial(white, {.baseColor = glm::vec4(0.9f, 0.9f, 0.9f, 1), .roughness = 1});
        scene.setVisible(panel, true);
        const float lit = ground(c.indirect, c.frames);
        scene.setMaterial(white,
                          {.baseColor = glm::vec4(0.9f, 0.9f, 0.9f, 1), .emissive = glm::vec3(3.0f), .roughness = 1});
        const float glowing = ground(c.indirect, c.frames);
        scene.setVisible(panel, false);
        const float without = ground(c.indirect, c.frames);
        std::printf("  %s: the ground in front of the lamp %.4f, with its glow %.4f, without the panel %.4f\n", c.name,
                    double(lit), double(glowing), double(without));
        CHECK(without > 0.02f, "%s: the light reaches the ground: %.4f", c.name, double(without));
        CHECK(std::abs(lit - without) < without * 0.05f && std::abs(glowing - without) < without * 0.05f,
              "%s: the lamp's mesh adds no light of its own: %.4f and %.4f against %.4f", c.name, double(lit),
              double(glowing), double(without));
    }
}

// RenderSettings::probeUpdatePeriod: the grid traces 1 / n of its probes per frame. A white tile on a black ground,
// in a black roof's shadow, is lit by the grid only, from a sunlit white wall beside it (little light bounces back, so
// the grid settles within the hysteresis). It holds its light while nothing changes, and after the sun doubles or
// halves it takes about n times as many frames to get halfway to its new light. Probes that come into a grid that
// scrolls by a cell are left out until their turn, not taken as black; a grid that jumps traces every probe.
QUENCH_TEST(renderer_probe_grid_updates_in_turns) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.indirectLight = IndirectLight::Probes;
    settings.probeSpacing = 1.0f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "the probe grid: ")) QUENCH_SKIP("no ray tracing: the sky's ambient light");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MaterialId white = scene.addMaterial({.baseColor = glm::vec4(0.9f, 0.9f, 0.9f, 1), .roughness = 1});
    const MaterialId black = scene.addMaterial({.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1), .roughness = 1});
    const auto place = [&](glm::vec3 half, glm::vec3 at, MaterialId material) {
        scene.addInstance({.mesh = addMesh(scene, boxMesh(half)),
                           .material = material,
                           .transform = glm::translate(glm::mat4(1.0f), at)});
    };
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(20.0f))), .material = black});
    place({0.5f, 0.01f, 1.5f}, {2.1f, 0.01f, 0}, white); // the tile, x 1.6..2.6
    place({0.1f, 1.5f, 3.0f}, {3.0f, 1.5f, 0}, white);   // the wall, its sunlit face at x 2.9
    place({0.6f, 0.05f, 1.6f}, {1.1f, 1.0f, 0}, black);  // the roof: its shadow covers x 1.5..2.7
    const LightId sun = addSun(scene, kSunDown);
    const auto setSun = [&](float intensity) {
        scene.setLight(sun, {.type = LightType::Directional, .color = glm::vec3(intensity), .direction = kSunDown});
    };
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = kTopView;
    view.probeCenter = glm::vec3(0.0f, 2.0f, 0.0f);
    // The strip of the tile x 2.0..2.4, z -1.2..1.2 (the camera sees it past the roof): several probes' worth, so
    // less of their noise.
    const glm::ivec2 from = pixelOf(view, {2.0f, 0, -1.2f}), to = pixelOf(view, {2.4f, 0, 1.2f});
    const auto light = [&](int frames) {
        const std::vector<Rgba8> pixels = settle(device, *renderer, scene, view, *target, frames);
        float v = 0.0f;
        int count = 0;
        for (int y = std::min(from.y, to.y); y <= std::max(from.y, to.y); ++y)
            for (int x = std::min(from.x, to.x); x <= std::max(from.x, to.x); ++x, ++count)
                v += sceneValue(at(pixels, {x, y})).g;
        return v / float(std::max(count, 1));
    };
    const auto setTurns = [&](int n) {
        settings.probeUpdatePeriod = n;
        renderer->setSettings(settings);
    };
    setSun(5.0f);
    // Without the grid, what the strip has of the sun past the shadow's filtered edge.
    settings.indirectLight = IndirectLight::Sky;
    renderer->setSettings(settings);
    const float direct = light(1);
    settings.indirectLight = IndirectLight::Probes;
    renderer->setSettings(settings);
    const float low = light(150);
    REQUIRE(low > 0.1f && direct < 0.2f * low, "the shadowed strip has bounce light: %.4f (%.4f without the grid)",
            double(low), double(direct));
    for (int n = 2; n <= 8; n *= 2) {
        setTurns(n);
        const float steady = light(2 * n);
        CHECK(renderer->stats().probes == 16u * 8u * 16u / unsigned(n), "%d turns: %u probes traced", n,
              renderer->stats().probes);
        CHECK(std::abs(steady / low - 1.0f) < 0.05f, "%d turns: the light holds: %.4f vs %.4f", n, double(steady),
              double(low));
    }
    // Light follows the sun: it settles at twice `low` with twice the sun, and halfway is 1.5 times `low`. The sun
    // doubles and halves in turn; the grid settles with every probe traced before each change.
    int halfway[4] = {};
    float high = 0.0f;
    for (int i = 0; i < 4; ++i) {
        const int n = 1 << i;
        const bool up = i % 2 == 0;
        setTurns(n);
        setSun(up ? 10.0f : 5.0f);
        int frames = 1;
        for (; frames < 100 * n; ++frames) {
            const float v = light(1);
            if (up ? v >= 1.5f * low : v <= 1.5f * low) break;
        }
        halfway[i] = frames;
        setTurns(1);
        const float settled = light(150);
        if (i == 0) high = settled;
    }
    std::printf("  bounce light %.4f, %.4f with twice the sun; frames to halfway with 1, 2, 4, 8 turns: %d %d %d %d\n",
                double(low), double(high), halfway[0], halfway[1], halfway[2], halfway[3]);
    CHECK(std::abs(high / low - 2.0f) < 0.1f, "twice the sun, twice the bounce light: %.4f, %.4f", double(low),
          double(high));
    for (int i = 1; i < 4; ++i) {
        const float expected = float(halfway[0] << i);
        CHECK(float(halfway[i]) > 0.75f * expected - 1.0f && float(halfway[i]) < 1.25f * expected + float(1 << i),
              "%d turns: %d frames to halfway, about %d times %d", 1 << i, halfway[i], 1 << i, halfway[0]);
    }

    // With the focus at -6 m the strip at 2..2.4 m now lies beyond the
    // continuous footprint, even though its outermost taps still reach it.
    view.probeCenter = glm::vec3(-6.0f, 2.0f, 0.0f);
    const float outside = light(150);
    CHECK(std::abs(outside - direct) < 0.02f * low, "beyond the footprint: %.4f, direct %.4f", double(outside),
          double(direct));

    // Straddle the scroll by 2 mm. Keep the strip in the fade on both sides
    // so a change in coverage cannot mask a drop from the untraced probes.
    const glm::vec3 before(-5.501f, 2.0f, 0.0f), after(-5.499f, 2.0f, 0.0f);
    // The grid ends at x 1.5 (its last probes before the strip), then scrolls a cell: the probes at x 2.5 come in,
    // one in 8 of them traced in that frame. Taken as black, the others would darken the strip in the frames whose
    // turn has none of its new probes; left out, the strip keeps its light or gets more from the traced ones nearer
    // the wall. The grid scrolls back and forth so that the scroll comes in every turn.
    view.probeCenter = before;
    const float edge = light(150);
    setTurns(8);
    float darkest = edge * 10.0f;
    for (int turn = 0; turn < 8; ++turn) {
        view.probeCenter = before;
        light(2);
        view.probeCenter = after;
        darkest = std::min(darkest, light(1));
        CHECK(renderer->stats().probes == 256u, "a scroll by a cell: %u probes traced", renderer->stats().probes);
    }
    const float later = light(8);
    std::printf("  a scroll by a cell with 8 turns: %.4f before, at least %.4f in the frame of the scroll, %.4f once "
                "the new probes were traced\n",
                double(edge), double(darkest), double(later));
    CHECK(edge > 0.2f * low && darkest > 0.9f * edge && later > edge,
          "the new probes left out until traced: at least %.4f, %.4f before and %.4f after", double(darkest),
          double(edge), double(later));

    // The grid jumps away (the strip outside it: no bounce light) and back: every probe is traced.
    view.probeCenter = glm::vec3(-14.0f, 2.0f, 0.0f);
    const float away = light(8);
    CHECK(renderer->stats().probes == 256u, "away: %u probes traced", renderer->stats().probes);
    view.probeCenter = glm::vec3(0.0f, 2.0f, 0.0f);
    const float back = light(1);
    CHECK(renderer->stats().probes == 16u * 8u * 16u, "a jump: %u probes traced", renderer->stats().probes);
    std::printf("  a jump away and back with 8 turns: %.4f, %.4f\n", double(away), double(back));
    CHECK(std::abs(away - direct) < 0.02f * low, "away: no bounce light (%.4f, %.4f without the grid)", double(away),
          double(direct));
    CHECK(std::abs(back / low - 1.0f) < 0.3f, "back: lit at once, %.4f vs %.4f", double(back), double(low));
}

// RenderSettings::probeCascades: the scene of the turns above, 1 m toward +x (so that the probes of a 2 m cascade,
// at odd coordinates, are outside the wall and the roof). With the grid's center 12 m away the strip is outside a
// 1 m grid (no bounce light) and inside the second, 2 m cascade of the same grid, which lights it. Near the center
// the first cascade lights the strip as one grid does, and classification (probes without surfaces near them left
// out) changes none of it.
QUENCH_TEST(renderer_probe_cascades) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.indirectLight = IndirectLight::Probes;
    settings.probeSpacing = 1.0f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "the probe grid: ")) QUENCH_SKIP("no ray tracing: the sky's ambient light");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MaterialId white = scene.addMaterial({.baseColor = glm::vec4(0.9f, 0.9f, 0.9f, 1), .roughness = 1});
    const MaterialId black = scene.addMaterial({.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1), .roughness = 1});
    const auto place = [&](glm::vec3 half, glm::vec3 at, MaterialId material) {
        scene.addInstance({.mesh = addMesh(scene, boxMesh(half)),
                           .material = material,
                           .transform = glm::translate(glm::mat4(1.0f), at)});
    };
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(40.0f))), .material = black});
    place({0.5f, 0.01f, 1.5f}, {3.1f, 0.01f, 0}, white);
    place({0.1f, 1.5f, 3.0f}, {4.0f, 1.5f, 0}, white);
    place({0.6f, 0.05f, 1.6f}, {2.1f, 1.0f, 0}, black);
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt(glm::vec3(1.0f, 9.0f, 0), glm::vec3(1.0f, 0, 0), glm::vec3(0, 0, -1));
    const glm::ivec2 from = pixelOf(view, {3.0f, 0, -1.2f}), to = pixelOf(view, {3.4f, 0, 1.2f});
    const auto light = [&](int frames) {
        const std::vector<Rgba8> pixels = settle(device, *renderer, scene, view, *target, frames);
        float v = 0.0f;
        int count = 0;
        for (int y = std::min(from.y, to.y); y <= std::max(from.y, to.y); ++y)
            for (int x = std::min(from.x, to.x); x <= std::max(from.x, to.x); ++x, ++count)
                v += sceneValue(at(pixels, {x, y})).g;
        return v / float(std::max(count, 1));
    };
    const auto use = [&](int cascades, bool classification) {
        settings.probeCascades = cascades;
        settings.probeClassification = classification;
        renderer->setSettings(settings);
    };
    settings.indirectLight = IndirectLight::Sky;
    renderer->setSettings(settings);
    const float direct = light(1);
    settings.indirectLight = IndirectLight::Probes;
    view.probeCenter = glm::vec3(1.0f, 2.0f, 0.0f);
    use(1, false);
    const float near1 = light(150);
    use(2, false);
    const float near2 = light(150);
    CHECK(renderer->stats().probes == 2u * 16u * 8u * 16u, "2 cascades: %u probes traced", renderer->stats().probes);
    settings.probeUpdatePeriod = 4;
    renderer->setSettings(settings);
    const float turns = light(8);
    CHECK(renderer->stats().probes == 2u * 16u * 8u * 16u / 4u, "2 cascades in 4 turns: %u probes traced",
          renderer->stats().probes);
    CHECK(std::abs(turns / near2 - 1.0f) < 0.05f, "2 cascades in 4 turns: the light holds, %.4f vs %.4f", double(turns),
          double(near2));
    settings.probeUpdatePeriod = 1;
    use(2, true);
    const float nearClassified = light(150);
    view.probeCenter = glm::vec3(-9.0f, 2.0f, 0.0f);
    use(1, false);
    const float far1 = light(150);
    use(2, false);
    const float far2 = light(150);
    use(3, true);
    const float far3 = light(150);
    CHECK(renderer->stats().probes == 3u * 16u * 8u * 16u, "3 cascades: %u probes traced", renderer->stats().probes);
    std::printf("  near the center: %.4f with 1 cascade, %.4f with 2, %.4f classified; 12 m away: %.4f with 1, %.4f "
                "with 2, %.4f with 3 classified (%.4f without the grid)\n",
                double(near1), double(near2), double(nearClassified), double(far1), double(far2), double(far3),
                double(direct));
    REQUIRE(near1 > 0.1f && direct < 0.2f * near1, "the shadowed strip has bounce light: %.4f (%.4f without the grid)",
            double(near1), double(direct));
    CHECK(std::abs(near2 / near1 - 1.0f) < 0.05f, "near the center the first cascade lights it: %.4f vs %.4f",
          double(near2), double(near1));
    CHECK(std::abs(nearClassified / near2 - 1.0f) < 0.05f, "classified: %.4f vs %.4f", double(nearClassified),
          double(near2));
    CHECK(std::abs(far1 - direct) < 0.02f * near1, "outside one grid: no bounce light (%.4f, %.4f without the grid)",
          double(far1), double(direct));
    CHECK(far2 > 0.5f * near1 && far2 < 1.5f * near1, "the second cascade lights it: %.4f (%.4f near the center)",
          double(far2), double(near1));
    CHECK(std::abs(far3 / far2 - 1.0f) < 0.1f, "a third cascade, classified: %.4f vs %.4f", double(far3), double(far2));
}

// RenderSettings::probeRelocation: two corridors 0.8 m wide between 2 m walls 0.9 m thick, along z, in the shadow of
// their walls toward the sun; their white floors are lit only by the sunlit faces of the other walls. The 1 m grid
// puts the probes of corridor A (at x -2) inside its walls and the ground, those of corridor B (at x 1.5) in its
// middle. Without relocation A's floor is dark; with the probes moved out of the walls it gets about the light B's
// probes give B's floor, and classification on top leaves it as it is.
QUENCH_TEST(renderer_probe_relocation) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.indirectLight = IndirectLight::Probes;
    settings.probeSpacing = 1.0f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "the probe grid: ")) QUENCH_SKIP("no ray tracing: the sky's ambient light");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MaterialId white = scene.addMaterial({.baseColor = glm::vec4(0.9f, 0.9f, 0.9f, 1), .roughness = 1});
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1), .roughness = 1});
    const MaterialId black = scene.addMaterial({.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1), .roughness = 1});
    const auto place = [&](glm::vec3 half, glm::vec3 at, MaterialId material) {
        scene.addInstance({.mesh = addMesh(scene, boxMesh(half)),
                           .material = material,
                           .transform = glm::translate(glm::mat4(1.0f), at)});
    };
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(20.0f))), .material = black});
    for (const float x : {-2.0f, 1.5f}) {
        place({0.45f, 1.0f, 2.0f}, {x - 0.85f, 1.0f, 0}, grey);
        place({0.45f, 1.0f, 2.0f}, {x + 0.85f, 1.0f, 0}, grey);
        place({0.38f, 0.01f, 2.0f}, {x, 0.01f, 0}, white);
    }
    scene.addLight({.type = LightType::Directional, .color = glm::vec3(15.0f), .direction = kSunDown});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // From high above with a narrow view, so that the camera sees both floors past the walls.
    View view = lookAt(glm::vec3(-0.25f, 20.0f, 0), glm::vec3(-0.25f, 0, 0), glm::vec3(0, 0, -1));
    view.fovY = 0.25f;
    view.probeCenter = glm::vec3(0.0f, 1.0f, 0.0f);
    std::vector<Rgba8> pixels;
    const auto floorLight = [&](float x) {
        const glm::ivec2 from = pixelOf(view, {x - 0.15f, 0, -1.2f}), to = pixelOf(view, {x + 0.15f, 0, 1.2f});
        float v = 0.0f;
        int count = 0;
        for (int y = std::min(from.y, to.y); y <= std::max(from.y, to.y); ++y)
            for (int px = std::min(from.x, to.x); px <= std::max(from.x, to.x); ++px, ++count)
                v += sceneValue(at(pixels, {px, y})).g;
        return v / float(std::max(count, 1));
    };
    const auto use = [&](bool relocation, bool classification) {
        settings.probeRelocation = relocation;
        settings.probeClassification = classification;
        renderer->setSettings(settings);
        // Settled, then the mean of 8 frames (each frame's rays turn: the light varies by a few percent).
        settle(device, *renderer, scene, view, *target, 250);
        glm::vec2 v(0.0f);
        for (int frame = 0; frame < 8; ++frame) {
            pixels = settle(device, *renderer, scene, view, *target, 1);
            v += glm::vec2(floorLight(-2.0f), floorLight(1.5f)) / 8.0f;
        }
        return v;
    };
    const glm::vec2 plain = use(false, false);
    const glm::vec2 moved = use(true, false);
    const glm::vec2 both = use(true, true);
    settings.indirectLight = IndirectLight::Sky;
    const glm::vec2 direct = use(false, false);
    std::printf("  floor light of A and B: %.4f %.4f in place, %.4f %.4f moved, %.4f %.4f moved and classified "
                "(%.4f %.4f without the grid)\n",
                double(plain.x), double(plain.y), double(moved.x), double(moved.y), double(both.x), double(both.y),
                double(direct.x), double(direct.y));
    REQUIRE(plain.y > 0.05f && direct.y < 0.2f * plain.y, "B's floor has bounce light: %.4f (%.4f without the grid)",
            double(plain.y), double(direct.y));
    CHECK(plain.x < 0.25f * plain.y, "A's probes in the walls: its floor dark, %.4f (B %.4f)", double(plain.x),
          double(plain.y));
    CHECK(moved.x > 0.6f * plain.y && moved.x < 1.6f * plain.y, "moved out: A's floor lit, %.4f (B %.4f)",
          double(moved.x), double(plain.y));
    CHECK(std::abs(both.x / moved.x - 1.0f) < 0.1f, "moved and classified: %.4f vs %.4f", double(both.x),
          double(moved.x));
}

// The temporal denoiser: a soft sun shadow traced with one ray per pixel, settled over frames, is closer to the same
// shadow traced with eight rays than the spatial filter's, and steadier from frame to frame.
QUENCH_TEST(renderer_temporal_ray_denoiser) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.sunShadows = SunShadows::RayTraced;
    settings.shadowSoftness = 6.0f;
    settings.shadowRays = 1;
    settings.ambientOcclusion = AmbientOcclusion::RayTraced;
    settings.occlusionRays = 1;
    settings.rayDenoiser = RayDenoiser::Temporal;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!rayTracingActive(device, *renderer)) QUENCH_SKIP("no ray tracing: shadow maps");
    CHECK(renderer->effects().rayDenoiser == RayDenoiser::Temporal, "the temporal denoiser runs");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyAmbient = e.groundAmbient = glm::vec3(0.3f);
    scene.setEnvironment(e);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance({.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {0, 1.5f, 0})});
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const auto run = [&](RayDenoiser denoiser, int rays, std::vector<Rgba8>* previous) {
        RenderSettings s = settings;
        s.rayDenoiser = denoiser;
        s.shadowRays = s.occlusionRays = rays;
        renderer->setSettings(s);
        std::vector<Rgba8> pixels = settle(device, *renderer, scene, kTopView, *target, 24);
        if (previous) *previous = pixels;
        return settle(device, *renderer, scene, kTopView, *target, 1);
    };
    std::vector<Rgba8> temporalBefore, spatialBefore;
    const std::vector<Rgba8> reference = run(RayDenoiser::Temporal, 8, nullptr);
    const std::vector<Rgba8> temporal = run(RayDenoiser::Temporal, 1, &temporalBefore);
    const std::vector<Rgba8> spatial = run(RayDenoiser::Spatial, 1, &spatialBefore);
    const ImageDiff t = compare(temporal, reference), s = compare(spatial, reference);
    const ImageDiff tf = compare(temporal, temporalBefore), sf = compare(spatial, spatialBefore);
    std::printf("  against 8 rays: temporal mean %.2f (%.2f%% over 16), spatial %.2f (%.2f%%); frame to frame: "
                "temporal %.2f, spatial %.2f\n",
                t.mean, t.over16 * 100.0, s.mean, s.over16 * 100.0, tf.mean, sf.mean);
    CHECK(t.mean < s.mean, "the temporal denoiser is closer to the reference: %.2f vs %.2f", t.mean, s.mean);
    CHECK(tf.mean < sf.mean * 0.75, "and steadier: %.2f vs %.2f", tf.mean, sf.mean);
}

// The acceleration structures over frames: rigid meshes are built once and replaced by compacted copies, the top
// level is refitted while only transforms change, and a refitted top level traces what a fresh build does.
QUENCH_TEST(renderer_ray_tracing_refit_and_compaction) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.sunShadows = SunShadows::RayTraced;
    settings.shadowSoftness = 0.0f;
    settings.rayDenoiser = RayDenoiser::Spatial; // hard shadows: the mask as traced, no history
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!rayTracingActive(device, *renderer)) QUENCH_SKIP("no ray tracing: shadow maps");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.6f, 0.6f, 0.6f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance({.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {-1.5f, 1.0f, 0})});
    const InstanceId moving = scene.addInstance(
        {.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {1.5f, 1.0f, 0})});
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());

    renderOnce(device, *renderer, scene, kTopView, *target);
    const RenderStats first = renderer->stats();
    renderOnce(device, *renderer, scene, kTopView, *target); // the first frame's command buffer has completed
    const RenderStats second = renderer->stats();
    renderOnce(device, *renderer, scene, kTopView, *target);
    const RenderStats third = renderer->stats();
    scene.setTransform(moving, glm::translate(glm::mat4(1.0f), {1.5f, 1.0f, 2.0f}));
    const std::vector<Rgba8> refitted = renderOnce(device, *renderer, scene, kTopView, *target);
    const RenderStats moved = renderer->stats();
    std::printf("  frame 1: %u builds, %llu bytes; frame 2: %u compactions, %llu bytes; frame 3: top refit %d; "
                "moved: top refit %d\n",
                first.rayBuilds, static_cast<unsigned long long>(first.rayMemoryBytes), second.rayCompactions,
                static_cast<unsigned long long>(second.rayMemoryBytes), int(third.rayTopRefit), int(moved.rayTopRefit));
    CHECK(first.rayBuilds == 2 && !first.rayTopRefit, "two bottom levels and the top level built: %u", first.rayBuilds);
    CHECK(second.rayCompactions == 2 && second.rayBuilds == 0 && !second.rayTopRefit,
          "both compacted, the top level built over the copies: %u compactions", second.rayCompactions);
    CHECK(second.rayMemoryBytes < first.rayMemoryBytes, "less memory after compaction: %llu vs %llu",
          static_cast<unsigned long long>(second.rayMemoryBytes),
          static_cast<unsigned long long>(first.rayMemoryBytes));
    CHECK(third.rayTopRefit && moved.rayTopRefit && third.rayCompactions == 0, "refits while only transforms change");

    // A fresh renderer builds its top level over the same (compacted) bottom levels.
    Result<Renderer> fresh = Renderer::create(device, settings);
    REQUIRE(fresh, "%s", fresh.error().c_str());
    const std::vector<Rgba8> built = renderOnce(device, *fresh, scene, kTopView, *target);
    CHECK(!fresh->stats().rayTopRefit, "built");
    const ImageDiff d = compare(refitted, built);
    std::printf("  refitted against built: mean %.3f, %.2f%% over 16\n", d.mean, d.over16 * 100.0);
    CHECK(d.mean < 0.05 && d.over16 == 0.0, "the same shadows: mean %.3f", d.mean);
    // The 1 m box between heights 0.5 and 1.5 shadows x 1.5 to 3.5 under the 45 degree sun (x 2 to 3.5 beside it), z
    // +-0.5 around the box: about 7 pixels across.
    const glm::ivec2 shadow = pixelOf(kTopView, {2.5f, 0, 2.0f}), old = pixelOf(kTopView, {2.5f, 0, 0});
    CHECK(sum(at(refitted, shadow)) * 4 < sum(at(refitted, old)), "the shadow moved with the box: %d vs %d",
          sum(at(refitted, shadow)), sum(at(refitted, old)));

    // The temporal denoiser's history does not trail the moved shadow (its anti-lag), also where the shadow is a few
    // pixels thin and the history clamp alone lets it fade in over the history's length.
    settings.rayDenoiser = RayDenoiser::Temporal;
    renderer->setSettings(settings);
    settle(device, *renderer, scene, kTopView, *target, 8);
    scene.setTransform(moving, glm::translate(glm::mat4(1.0f), {1.5f, 1.0f, 0.0f}));
    const std::vector<Rgba8> after = renderOnce(device, *renderer, scene, kTopView, *target);
    const std::vector<Rgba8> settled = settle(device, *renderer, scene, kTopView, *target, 16);
    std::printf("  temporal denoiser, the frame after a move back: new shadow %d (settled %d), where it was %d "
                "(settled %d)\n",
                sum(at(after, old)), sum(at(settled, old)), sum(at(after, shadow)), sum(at(settled, shadow)));
    CHECK(sum(at(after, old)) < sum(at(settled, old)) + 40, "the new shadow at once: %d, settled %d",
          sum(at(after, old)), sum(at(settled, old)));
    CHECK(sum(at(after, shadow)) + 20 > sum(at(settled, shadow)), "lit at once where it was: %d, settled %d",
          sum(at(after, shadow)), sum(at(settled, shadow)));
}

// RenderSettings::rayHitTextures: how many material textures the hits can read. With too few the largest from the eye
// keeps its own, more make room for all, fewer give the memory back. A texture that joins later looks as one that was
// there from the start, in its lower mip levels too.
QUENCH_TEST(renderer_ray_hit_texture_limit) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.reflections = Reflections::RayTraced;
    settings.rayHitTextures = 4;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "ray-traced reflections: ")) QUENCH_SKIP("no ray tracing: sky reflections");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addInstance(
        {.mesh = addMesh(scene, planeMesh(glm::vec2(10.0f))),
         .material = scene.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 0.0f, .metallic = 1.0f})});
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    // A box that glows in the colors of its texture, and white without one.
    const auto add = [&](std::uint32_t side, glm::vec3 place, float scale, auto&& texel) {
        std::vector<Rgba8> pixels(side * side);
        for (std::uint32_t i = 0; i < pixels.size(); ++i) pixels[i] = texel(i % side, i / side);
        const Result<TextureId> t = scene.addTexture(
            {.width = side, .height = side, .pixels = std::as_bytes(std::span(pixels)), .mipmaps = false});
        CHECK(t, "%s", t.error().c_str());
        MaterialDesc glow{.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), .emissive = glm::vec3(1.0f)};
        if (t) glow.textures[3] = *t;
        scene.addInstance({.mesh = box,
                           .material = scene.addMaterial(glow),
                           .transform = glm::scale(glm::translate(glm::mat4(1.0f), place), glm::vec3(scale))});
    };
    for (int i = 0; i < 200; ++i)
        add(4, {0.5f * float(i % 20) - 4.75f, 3.0f + 0.5f * float(i / 20), -8.0f}, 0.4f,
            [](std::uint32_t, std::uint32_t) { return Rgba8{0, 0, 255, 255}; });
    add(4, {-0.8f, 1.0f, -2.0f}, 1.0f, [](std::uint32_t, std::uint32_t) { return Rgba8{255, 0, 0, 255}; });
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 1.0f, 3.0f), glm::vec3(0, 0, -1.0f));
    const glm::ivec2 red = pixelOf(view, {-0.8f, -1.0f, -2.0f}), fine = pixelOf(view, {0.8f, -1.0f, -2.0f});
    std::uint64_t small = 0;
    for (const std::uint32_t most : {4u, 256u, 4u}) {
        settings.rayHitTextures = most;
        renderer->setSettings(settings);
        const std::vector<Rgba8> pixels = settle(device, *renderer, scene, view, *target, 8);
        REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
        const RenderStats& s = renderer->stats();
        const Rgba8 p = at(pixels, red);
        std::printf("  room for %u: %u of %u textures, %llu KiB, the near box %d %d %d\n", most, s.hitTextures,
                    s.hitColorTexturesWanted, static_cast<unsigned long long>(s.rayMemoryBytes >> 10), p.r, p.g, p.b);
        CHECK(s.hitColorTexturesWanted == 201 && s.hitDataTexturesWanted == 0, "%u and %u wanted",
              s.hitColorTexturesWanted, s.hitDataTexturesWanted);
        CHECK(s.hitTextures == std::min(most, 201u), "%u textures with room for %u", s.hitTextures, most);
        CHECK(p.r > 100 && p.r > p.b * 2, "the near box keeps its red: %d %d %d", p.r, p.g, p.b);
        if (most == 256) {
            CHECK(s.rayMemoryBytes > small + (80u << 20), "more room takes more memory");
        } else if (small == 0) {
            small = s.rayMemoryBytes;
        } else {
            CHECK(s.rayMemoryBytes == small, "%llu bytes again (%llu)",
                  static_cast<unsigned long long>(s.rayMemoryBytes), static_cast<unsigned long long>(small));
        }
    }

    // One more beside 201 others: its mip levels are made apart from theirs.
    settings.rayHitTextures = 256;
    renderer->setSettings(settings);
    settle(device, *renderer, scene, view, *target, 2);
    add(256, {0.8f, 1.0f, -2.0f}, 1.0f,
        [](std::uint32_t x, std::uint32_t y) { return (x + y) % 2 ? Rgba8{255, 255, 0, 255} : Rgba8{0, 0, 0, 255}; });
    const std::vector<Rgba8> joined = settle(device, *renderer, scene, view, *target, 32);
    CHECK(renderer->stats().hitTextures == 202, "%u textures", renderer->stats().hitTextures);
    Result<Renderer> other = Renderer::create(device, settings);
    REQUIRE(other, "%s", other.error().c_str());
    const std::vector<Rgba8> together = settle(device, *other, scene, view, *target, 32);
    REQUIRE(joined.size() == kSize * kSize && together.size() == joined.size(), "%zu pixels", joined.size());
    const Rgba8 a = at(joined, fine), b = at(together, fine);
    const ImageDiff d = compare(joined, together);
    std::printf("  a fine checker that joined %d %d %d, from the start %d %d %d; image mean %.3f, %.2f%% over 16\n",
                a.r, a.g, a.b, b.r, b.g, b.b, d.mean, d.over16 * 100.0);
    CHECK(a.r > 60 && a.g > 60 && a.b * 3 < a.r, "the mean of its texels in the mirror: %d %d %d", a.r, a.g, a.b);
    CHECK(d.mean < 0.1 && d.over16 == 0.0, "the same picture: mean %.3f, %.2f%% over 16", d.mean, d.over16 * 100.0);
}

// The rays' data is freed when no frame wants rays for RenderSettings::rayHoldFrames, and made again by the next one.
QUENCH_TEST(renderer_ray_data_is_freed) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings traced = shadowSettings();
    traced.sunShadows = SunShadows::RayTraced;
    traced.reflections = Reflections::RayTraced; // for the hit textures and every mesh's triangles; nothing is glossy
    traced.shadowSoftness = 0.0f;
    traced.rayDenoiser = RayDenoiser::Spatial;
    traced.rayHoldFrames = 3;
    Result<Renderer> renderer = Renderer::create(device, traced);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!rayTracingActive(device, *renderer)) QUENCH_SKIP("no ray tracing: shadow maps");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const std::vector<Rgba8> orange(16, Rgba8{230, 140, 40, 255});
    const Result<TextureId> paint =
        scene.addTexture({.width = 4, .height = 4, .pixels = std::as_bytes(std::span(orange)), .mipmaps = false});
    REQUIRE(paint, "%s", paint.error().c_str());
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.6f, 0.6f, 0.6f, 1.0f), .roughness = 0.9f});
    const MaterialId painted = scene.addMaterial({.roughness = 0.9f, .textures = {*paint}});
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(10.0f))), .material = grey});
    scene.addInstance({.mesh = addMesh(scene, boxMesh(glm::vec3(0.5f))),
                       .material = painted,
                       .transform = glm::translate(glm::mat4(1.0f), {-1.5f, 1.0f, 0})});
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    RenderSettings plain = traced;
    plain.sunShadows = SunShadows::ShadowMaps;
    plain.reflections = Reflections::Sky;
    const auto frames = [&](Renderer& r, const RenderSettings& s, int count) {
        r.setSettings(s);
        std::vector<Rgba8> pixels;
        for (int i = 0; i < count; ++i) pixels = renderOnce(device, r, scene, kTopView, *target);
        return pixels;
    };

    const std::vector<Rgba8> before = frames(*renderer, traced, 4);
    const std::uint64_t held = renderer->stats().rayMemoryBytes;
    CHECK(held > 100000 && renderer->stats().hitTextures == 1, "%llu bytes, %u hit textures",
          static_cast<unsigned long long>(held), renderer->stats().hitTextures);
    // A short break costs nothing.
    frames(*renderer, plain, 2);
    CHECK(renderer->stats().rayMemoryBytes > held / 2, "kept for two frames: %llu bytes",
          static_cast<unsigned long long>(renderer->stats().rayMemoryBytes));
    frames(*renderer, traced, 1);
    CHECK(renderer->stats().rayBuilds == 0, "nothing built after a short break: %u", renderer->stats().rayBuilds);
    // A longer one frees everything.
    frames(*renderer, plain, 3);
    CHECK(renderer->stats().rayMemoryBytes < 4096, "freed in the third frame: %llu of %llu bytes",
          static_cast<unsigned long long>(renderer->stats().rayMemoryBytes), static_cast<unsigned long long>(held));
    frames(*renderer, plain, 5);
    frames(*renderer, traced, 1);
    CHECK(renderer->stats().rayBuilds == 2 && !renderer->stats().rayTopRefit, "built again: %u bottom levels",
          renderer->stats().rayBuilds);
    const std::vector<Rgba8> after = frames(*renderer, traced, 3);
    CHECK(renderer->stats().rayMemoryBytes == held && renderer->stats().hitTextures == 1, "%llu bytes as before (%llu)",
          static_cast<unsigned long long>(renderer->stats().rayMemoryBytes), static_cast<unsigned long long>(held));
    const ImageDiff d = compare(before, after);
    CHECK(d.mean < 0.05 && d.over16 == 0.0, "the same picture: mean %.3f, %.2f%% over 16", d.mean, d.over16 * 100.0);
    // A hold that ends while the rays are off already.
    plain.rayHoldFrames = 0;
    frames(*renderer, plain, 8);
    CHECK(renderer->stats().rayMemoryBytes > held / 2, "0 keeps the data");
    plain.rayHoldFrames = 3;
    frames(*renderer, plain, 3);
    CHECK(renderer->stats().rayMemoryBytes < 4096, "freed once a hold is set");

    // The bottom levels belong to the scene: another renderer that traces it keeps them.
    Result<Renderer> second = Renderer::create(device, traced);
    REQUIRE(second, "%s", second.error().c_str());
    frames(*renderer, traced, 3);
    renderer->setSettings(plain);
    for (int i = 0; i < 6; ++i) {
        renderOnce(device, *second, scene, kTopView, *target);
        CHECK(second->stats().rayBuilds == 0, "frame %d of the other renderer built %u", i, second->stats().rayBuilds);
        renderOnce(device, *renderer, scene, kTopView, *target);
    }
    CHECK(renderer->stats().rayMemoryBytes < 4096, "this renderer's own data is freed");
    // Freed for both and built again by the first: the second has a top level from before that.
    second->setSettings(plain);
    for (int i = 0; i < 3; ++i) renderOnce(device, *renderer, scene, kTopView, *target);
    frames(*renderer, traced, 3);
    const std::vector<Rgba8> other = frames(*second, traced, 1);
    CHECK(!second->stats().rayTopRefit, "a top level over freed bottom levels is built again");
    CHECK(compare(before, other).over16 == 0.0, "and traces the same picture");
}

// What the rays cannot or need not meet stays out of the top level: instances squashed into a plane, a line or a point
// (a refit with one can lose its neighbours), without the path tracer see-through surfaces that cast no shadow, and
// instances with InstanceDesc::rayTraced off, whose meshes take no memory for the rays.
QUENCH_TEST(renderer_ray_tracing_leaves_out) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.sunShadows = SunShadows::RayTraced;
    settings.reflections = Reflections::RayTraced; // rays that look for every surface, not for casters alone
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!rayTracingActive(device, *renderer)) QUENCH_SKIP("no ray tracing: shadow maps");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.6f, 0.6f, 0.6f, 1.0f), .roughness = 0.9f});
    const MaterialId veil = scene.addMaterial(
        {.baseColor = glm::vec4(0.6f, 0.6f, 0.6f, 0.2f), .blend = BlendMode::AlphaBlend, .shadows = ShadowMode::None});
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(10.0f))), .material = grey});
    const auto at = [](const glm::vec3& p) { return glm::translate(glm::mat4(1.0f), p); };
    scene.addInstance({.mesh = box, .material = grey, .transform = at({-1.5f, 1.0f, 0})});
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    renderOnce(device, *renderer, scene, kTopView, *target);
    const std::uint32_t plain = renderer->stats().rayInstances;
    CHECK(plain == 2, "the ground and the box: %u", plain);

    const glm::mat4 turned = glm::rotate(at({1.5f, 1.0f, 0}), 0.7f, glm::vec3(0.6f, 0.0f, 0.8f));
    // Drawn as a flat quad whose third axis lies in the plane of the others, but for the rounding of its numbers.
    glm::mat4 quad = turned;
    quad[1] = 0.7f * quad[0] + 0.3f * quad[2] + 1e-7f * turned[1];
    const InstanceId plane = scene.addInstance({.mesh = box, .material = grey, .transform = quad});
    scene.addInstance({.mesh = box, .material = grey, .transform = glm::scale(turned, {1.0f, 0.0f, 1.0f})});
    scene.addInstance({.mesh = box, .material = grey, .transform = glm::scale(turned, glm::vec3(0.0f))});
    scene.addInstance({.mesh = box, .material = veil, .transform = at({3.0f, 1.0f, 0})});
    renderOnce(device, *renderer, scene, kTopView, *target);
    CHECK(renderer->stats().rayInstances == plain, "squashed or see-through ones in the top level: %u",
          renderer->stats().rayInstances);
    // A thin plate has a volume.
    scene.setTransform(plane, glm::scale(turned, {1.0f, 0.002f, 1.0f}));
    renderOnce(device, *renderer, scene, kTopView, *target);
    CHECK(renderer->stats().rayInstances == plain + 1, "a thin plate counts: %u", renderer->stats().rayInstances);

    // A caster of a mesh of its own over the open ground, first kept from the rays, then the same one among them.
    for (int i = 0; i < 4; ++i) renderOnce(device, *renderer, scene, kTopView, *target); // compacted by now
    const std::uint64_t held = renderer->stats().rayMemoryBytes;
    const std::uint32_t drawn = renderer->stats().instances;
    InstanceDesc desc{.mesh = addMesh(scene, sphereMesh(0.5f, 64, 32)),
                      .material = grey,
                      .transform = at({0, 1.0f, 2.5f}),
                      .rayTraced = false};
    const InstanceId apart = scene.addInstance(desc);
    renderOnce(device, *renderer, scene, kTopView, *target);
    const RenderStats without = renderer->stats();
    CHECK(without.rayInstances == plain + 1 && without.rayBuilds == 0 && without.rayMemoryBytes == held,
          "kept from the rays: %u instances, %u builds, %llu bytes (%llu before)", without.rayInstances,
          without.rayBuilds, static_cast<unsigned long long>(without.rayMemoryBytes),
          static_cast<unsigned long long>(held));
    CHECK(without.instances == drawn + 1, "drawn all the same: %u, %u before", without.instances, drawn);
    scene.removeInstance(apart);
    desc.rayTraced = true;
    scene.addInstance(desc);
    renderOnce(device, *renderer, scene, kTopView, *target);
    CHECK(renderer->stats().rayInstances == plain + 2 && renderer->stats().rayMemoryBytes > held,
          "among the rays: %u instances, %llu bytes", renderer->stats().rayInstances,
          static_cast<unsigned long long>(renderer->stats().rayMemoryBytes));
}

// The indirect light's furnace: under a uniform sky of radiance 1 whose ambient values are 1 too, the probe grid and
// the per-pixel rays light an open floor and a sphere on it as the sky's ambient light does (the grid's light has
// the scale of Environment::skyAmbient); the sphere a little less, as it also sees the darker floor.
QUENCH_TEST(renderer_indirect_light_furnace) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.indirectLight = IndirectLight::Probes;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "the probe grid: ")) QUENCH_SKIP("no ray tracing: the sky's ambient light");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyZenith = e.skyHorizon = e.skyGround = glm::vec3(1.0f);
    e.fogColor = glm::vec3(1.0f / 0.85f); // skyRadiance's below-horizon blend
    e.skyAmbient = e.groundAmbient = glm::vec3(1.0f);
    scene.setEnvironment(e);
    const MaterialId white = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .roughness = 1.0f});
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(20.0f))), .material = white});
    scene.addInstance({.mesh = addMesh(scene, sphereMesh(1.0f)),
                       .material = white,
                       .transform = glm::translate(glm::mat4(1.0f), {0, 1.0f, 0})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt(glm::vec3(0, 3.5f, 6.0f), glm::vec3(0, 0.5f, 0));
    view.probeCenter = glm::vec3(0, 1.0f, 0);
    const auto measure = [&](IndirectLight mode) {
        settings.indirectLight = mode;
        renderer->setSettings(settings);
        const std::vector<Rgba8> pixels = settle(device, *renderer, scene, view, *target, 48);
        const auto mean = [&](glm::vec3 p) {
            const glm::ivec2 c = pixelOf(view, p);
            float v = 0.0f;
            for (int y = -1; y <= 1; ++y)
                for (int x = -1; x <= 1; ++x) v += sceneValue(at(pixels, c + glm::ivec2(x, y))).g / 9.0f;
            return v;
        };
        return glm::vec2(mean({2.6f, 0, 1.0f}), mean({0, 1.5f, 0.866f}));
    };
    const glm::vec2 sky = measure(IndirectLight::Sky), probes = measure(IndirectLight::Probes),
                    traced = measure(IndirectLight::RayTraced);
    std::printf("  floor / sphere: sky %.3f %.3f, probes %.3f %.3f, traced %.3f %.3f\n", double(sky.x), double(sky.y),
                double(probes.x), double(probes.y), double(traced.x), double(traced.y));
    const auto gathered = measure(IndirectLight::ScreenSpace);
    const auto hybrid = measure(IndirectLight::Hybrid);
    std::printf("  floor / sphere: screen %.3f %.3f, hybrid %.3f %.3f\n", double(gathered.x), double(gathered.y),
                double(hybrid.x), double(hybrid.y));
    const auto screenProbes = measure(IndirectLight::Gather);
    std::printf("  floor / sphere: screen probes %.3f %.3f\n", double(screenProbes.x), double(screenProbes.y));
    for (const glm::vec2 v : {probes, traced, gathered, hybrid, screenProbes}) {
        CHECK(std::abs(v.x / sky.x - 1.0f) < 0.06f, "the open floor as with the sky's light: %.3f vs %.3f", double(v.x),
              double(sky.x));
        CHECK(v.y / sky.y > 0.85f && v.y / sky.y < 1.03f, "the sphere about as with the sky's light: %.3f vs %.3f",
              double(v.y), double(sky.y));
    }
}

// The per-pixel indirect light settles in a still scene: a floor under a black roof is lit only by the uniform sky
// that a few of its rays see past the roof's edges, so a pixel's 3 x 3 new samples often all see the roof (a history
// clamped to their spread alone would follow them: grain that never settles, and a biased mean). With the temporal
// denoiser the light under the roof changes little from frame to frame, and its mean is that of the spatial filter's
// over many frames (no history, no clamp).
QUENCH_TEST(renderer_indirect_light_settles) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.indirectLight = IndirectLight::RayTraced;
    settings.rayDenoiser = RayDenoiser::Temporal;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "ray-traced indirect light: "))
        QUENCH_SKIP("no ray tracing: the sky's ambient light");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyZenith = e.skyHorizon = e.skyGround = glm::vec3(1.0f);
    e.fogColor = glm::vec3(1.0f / 0.85f); // skyRadiance's below-horizon blend
    scene.setEnvironment(e);
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(20.0f))),
                       .material = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1), .roughness = 1})});
    scene.addInstance({.mesh = addMesh(scene, boxMesh(glm::vec3(3.0f, 0.05f, 3.0f))),
                       .material = scene.addMaterial({.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1), .roughness = 1}),
                       .transform = glm::translate(glm::mat4(1.0f), {0, 1.0f, 0})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt(glm::vec3(0, 0.6f, 5.0f), glm::vec3(0, 0.0f, 0));
    view.probeCenter = glm::vec3(0, 1.0f, 0);
    // The floor under the roof, x -1..1, z 0..1.5.
    const glm::ivec2 from = pixelOf(view, {-1.0f, 0, 0.0f}), to = pixelOf(view, {1.0f, 0, 1.5f});
    const auto light = [&](const std::vector<Rgba8>& pixels, std::vector<float>* values) {
        float mean = 0.0f;
        int count = 0;
        for (int y = std::min(from.y, to.y); y <= std::max(from.y, to.y); ++y)
            for (int x = std::min(from.x, to.x); x <= std::max(from.x, to.x); ++x, ++count) {
                const float v = sceneValue(at(pixels, {x, y})).g;
                mean += v;
                if (values) values->push_back(v);
            }
        return mean / float(std::max(count, 1));
    };
    std::vector<float> first, second;
    light(settle(device, *renderer, scene, view, *target, 64), &first);
    light(settle(device, *renderer, scene, view, *target, 1), &second);
    REQUIRE(!first.empty() && first.size() == second.size(), "%zu pixels", first.size());
    float temporal = 0.0f, change = 0.0f;
    for (std::size_t i = 0; i < first.size(); ++i) {
        temporal += second[i] / float(first.size());
        change += std::abs(second[i] - first[i]) / float(first.size());
    }
    settings.rayDenoiser = RayDenoiser::Spatial;
    renderer->setSettings(settings);
    float spatial = 0.0f;
    for (int frame = 0; frame < 64; ++frame) spatial += light(settle(device, *renderer, scene, view, *target, 1), {});
    spatial /= 64.0f;
    std::printf("  under the roof: temporal %.4f, its change from frame to frame %.4f (%.1f%%); spatial over 64 "
                "frames %.4f\n",
                double(temporal), double(change), 100.0 * double(change / temporal), double(spatial));
    CHECK(spatial > 0.02f, "the floor under the roof has sky light: %.4f", double(spatial));
    CHECK(change < 0.05f * temporal, "it settles: %.4f from frame to frame of %.4f", double(change), double(temporal));
    CHECK(std::abs(temporal / spatial - 1.0f) < 0.05f, "with the mean of many frames: %.4f vs %.4f", double(temporal),
          double(spatial));
}

// How a traced signal rests in a still scene: over the ground between two points, the mean of 8 frames after 64, how
// much a pixel changes from one frame to the next (both temporal), and the mean of 64 frames of the spatial filter.
struct Rest {
    float mean = 0.0f, change = 0.0f, spatial = 0.0f;
};
Rest restOf(gpu::Device& device, Renderer& renderer, RenderSettings settings, Scene& scene, const View& view,
            const gpu::Texture& target, const glm::vec3& a, const glm::vec3& b) {
    const glm::ivec2 p = pixelOf(view, a), q = pixelOf(view, b);
    const glm::ivec2 from = glm::min(p, q), to = glm::max(p, q);
    const auto read = [&](int frames) {
        const std::vector<Rgba8> pixels = settle(device, renderer, scene, view, target, frames);
        std::vector<float> values;
        for (int y = from.y; y <= to.y; ++y)
            for (int x = from.x; x <= to.x; ++x) values.push_back(sceneValue(at(pixels, {x, y})).g);
        return values;
    };
    const auto mean = [](const std::vector<float>& values) {
        float sum = 0.0f;
        for (const float v : values) sum += v;
        return sum / float(std::max<std::size_t>(values.size(), 1));
    };
    Rest rest;
    settings.rayDenoiser = RayDenoiser::Temporal;
    renderer.setSettings(settings);
    std::vector<float> before = read(64);
    for (int frame = 0; frame < 8; ++frame) {
        const std::vector<float> now = read(1);
        float change = 0.0f;
        for (std::size_t i = 0; i < now.size(); ++i) change += std::abs(now[i] - before[i]);
        rest.change += change / float(now.size()) / 8.0f;
        rest.mean += mean(now) / 8.0f;
        before = now;
    }
    settings.rayDenoiser = RayDenoiser::Spatial;
    renderer.setSettings(settings);
    for (int frame = 0; frame < 64; ++frame) rest.spatial += mean(read(1)) / 64.0f;
    std::printf("  temporal %.4f, its change from frame to frame %.4f (%.1f%%); spatial over 64 frames %.4f\n",
                double(rest.mean), double(rest.change), 100.0 * double(rest.change / rest.mean), double(rest.spatial));
    return rest;
}

// One ray per pixel into a wide lobe that meets a small bright panel now and then: the reflection settles, with the
// mean of many frames, and as well with a roughness cutoff of 1.
QUENCH_TEST(renderer_rough_reflections_settle) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.reflections = Reflections::RayTraced;
    settings.reflectionRoughness = 1.0f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "ray-traced reflections: ")) QUENCH_SKIP("no ray tracing: sky reflections");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(20.0f))),
                       .material = scene.addMaterial({.baseColor = {0.5f, 0.5f, 0.5f, 1}, .roughness = 0.4f})});
    scene.addInstance({.mesh = addMesh(scene, boxMesh({0.4f, 0.4f, 0.05f})),
                       .material = scene.addMaterial({.baseColor = {0, 0, 0, 1}, .emissive = glm::vec3(20.0f)}),
                       .transform = glm::translate(glm::mat4(1.0f), {0, 1.2f, -3.0f})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt({0, 1.5f, 3.0f}, {0, 0, -0.5f});
    const Rest r = restOf(device, *renderer, settings, scene, view, *target, {-0.8f, 0, -1.2f}, {0.8f, 0, 0.6f});
    CHECK(r.spatial > 0.01f, "the panel shows in the floor: %.4f", double(r.spatial));
    CHECK(r.change < 0.05f * r.mean, "it settles: %.4f from frame to frame of %.4f", double(r.change), double(r.mean));
    CHECK(std::abs(r.mean / r.spatial - 1.0f) < 0.08f, "with the mean of many frames: %.4f vs %.4f", double(r.mean),
          double(r.spatial));
}

// The same for the soft shadow of a local light, one ray per pixel: the deep penumbra, where few rays see the lamp.
QUENCH_TEST(renderer_lamp_shadows_settle) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.localLightShadows = 1;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "ray-traced local light shadows: "))
        QUENCH_SKIP("no ray tracing: unshadowed area lights");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.6f, 0.6f, 0.6f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(10.0f))), .material = grey});
    scene.addInstance({.mesh = addMesh(scene, boxMesh(glm::vec3(0.5f))),
                       .material = grey,
                       .transform = glm::translate(glm::mat4(1.0f), {0, 1.5f, 0})});
    scene.addLight(
        {.type = LightType::Rect, .intensity = 20.0f, .position = {0, 3.0f, 0}, .range = 12.0f, .size = {1.0f, 1.0f}});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 4.0f, 6.0f), glm::vec3(0));
    const Rest r = restOf(device, *renderer, settings, scene, view, *target, {0.8f, 0, -0.3f}, {1.2f, 0, 0.6f});
    CHECK(r.spatial > 0.01f, "some of the lamp is seen: %.4f", double(r.spatial));
    CHECK(r.change < 0.05f * r.mean, "it settles: %.4f from frame to frame of %.4f", double(r.change), double(r.mean));
    CHECK(std::abs(r.mean / r.spatial - 1.0f) < 0.08f, "with the mean of many frames: %.4f vs %.4f", double(r.mean),
          double(r.spatial));
}

// The MetalFX denoising upscaler (gpu::Caps::denoisedUpscaling): the raw one-ray shadows and occlusion at half size,
// denoised and upscaled from the G-buffer, against eight rays at full size; without it the temporal upscaler and
// the engine's denoiser.
QUENCH_TEST(renderer_denoised_upscaling) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = shadowSettings();
    settings.sunShadows = SunShadows::RayTraced;
    settings.shadowSoftness = 6.0f;
    settings.shadowRays = 8;
    settings.ambientOcclusion = AmbientOcclusion::RayTraced;
    settings.occlusionRays = 8;
    settings.antiAliasing = AntiAliasing::Taa;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!rayTracingActive(device, *renderer)) QUENCH_SKIP("no ray tracing: shadow maps");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyAmbient = e.groundAmbient = glm::vec3(0.3f);
    scene.setEnvironment(e);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance({.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {0, 1.5f, 0})});
    addSun(scene, kSunDown);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const std::vector<Rgba8> reference = settle(device, *renderer, scene, kTopView, *target, 24);
    REQUIRE(reference.size() == kSize * kSize, "%zu pixels", reference.size());

    settings.shadowRays = settings.occlusionRays = 1;
    settings.renderScale = 0.5f;
    settings.upscaling = Upscaling::TemporalDenoised;
    renderer->setSettings(settings);
    const bool denoised = renderer->effects().upscaling == Upscaling::TemporalDenoised;
    if (!denoised) {
        CHECK(!device.caps().denoisedUpscaling, "the denoising upscaler on the device, not used");
        CHECK(renderer->effects().upscaling ==
                  (device.caps().temporalUpscaling ? Upscaling::Temporal : Upscaling::Bilinear),
              "the temporal upscaler in its place");
        CHECK(std::ranges::any_of(renderer->fallbacks(),
                                  [](const std::string& l) { return l.starts_with("denoising upscaler: "); }),
              "Renderer::fallbacks names the denoising upscaler");
    }
    std::vector<Rgba8> previous = settle(device, *renderer, scene, kTopView, *target, 32);
    const std::vector<Rgba8> upscaled = settle(device, *renderer, scene, kTopView, *target, 1);
    CHECK(renderer->stats().renderWidth == kSize / 2, "render width %u", renderer->stats().renderWidth);
    const ImageDiff d = compare(upscaled, reference), f = compare(upscaled, previous);
    std::printf("  %s at half size, one ray, against eight at full size: mean %.2f (%.2f%% over 16); frame to "
                "frame %.2f\n",
                denoised ? "denoising upscaler" : "temporal upscaler and the engine's denoiser", d.mean,
                d.over16 * 100.0, f.mean);
    CHECK(d.mean < 4.0 && d.over16 < 0.12, "mean %.2f, %.2f%% over 16", d.mean, d.over16 * 100.0);
    // The ground fills the view: its border, where a pixel has no neighbour on one side, is as bright as the rest.
    constexpr int kLast = int(kSize) - 1;
    for (const std::vector<Rgba8>* image : {&reference, &upscaled})
        for (const glm::ivec2 p : {glm::ivec2(0, 0), glm::ivec2(kLast, 0), glm::ivec2(0, kLast), glm::ivec2(kLast),
                                   glm::ivec2(8, 0), glm::ivec2(8, kLast), glm::ivec2(0, 8), glm::ivec2(kLast, 8)})
            CHECK(std::abs(sum(at(*image, p)) - sum(at(*image, {8, 8}))) < 24, "%s at %d, %d: %d, %d inside",
                  image == &reference ? "full size" : "half size", p.x, p.y, sum(at(*image, p)),
                  sum(at(*image, {8, 8})));
    if (d.mean >= 4.0 || d.over16 >= 0.12) test::saveImages("denoised_upscaling", {&reference, &upscaled}, kSize);
    CHECK(f.mean < 1.0, "steady: %.2f from frame to frame", f.mean);
    if (!denoised) QUENCH_SKIP("no denoising upscaler on this device");

    settings.upscaling = Upscaling::Temporal;
    renderer->setSettings(settings);
    previous = settle(device, *renderer, scene, kTopView, *target, 32);
    const std::vector<Rgba8> engine = settle(device, *renderer, scene, kTopView, *target, 1);
    const ImageDiff de = compare(engine, reference), fe = compare(engine, previous);
    std::printf("  the temporal upscaler and the engine's denoiser: mean %.2f (%.2f%% over 16); frame to frame %.2f\n",
                de.mean, de.over16 * 100.0, fe.mean);
}

// ---------------------------------------------------------------- area lights and anisotropic GGX

namespace {

// The light an area light sends from a white rough ground point P toward V, integrated over the light's surface on
// the CPU with the standard surface's BRDF ((1 - F) Lambert + GGX, as quenchDirectLight): the value the raster's LTC
// approximates and the path tracer converges to.
struct AreaSample {
    glm::vec3 point;
    glm::vec3 normal;
    float area;
};

std::vector<AreaSample> areaSamples(const LightDesc& l, int n) {
    std::vector<AreaSample> out;
    const glm::vec3 t = glm::normalize(l.tangent);
    if (l.type == LightType::Tube) {
        const glm::vec3 e1 =
            glm::normalize(glm::cross(t, std::abs(t.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
        const glm::vec3 e2 = glm::cross(t, e1);
        const float r = l.size.y, half = 0.5f * l.size.x;
        const float da = 2.0f * glm::pi<float>() * r * 2.0f * half / float(n * n);
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < n; ++j) {
                const float phi = 2.0f * glm::pi<float>() * (float(i) + 0.5f) / float(n);
                const float s = ((float(j) + 0.5f) / float(n) * 2.0f - 1.0f) * half;
                const glm::vec3 nrm = std::cos(phi) * e1 + std::sin(phi) * e2;
                out.push_back({l.position + t * s + nrm * r, nrm, da});
            }
        return out;
    }
    const glm::vec3 nrm = glm::normalize(l.direction);
    const glm::vec3 tt = glm::normalize(t - nrm * glm::dot(nrm, t));
    const glm::vec3 b = glm::cross(nrm, tt);
    if (l.type == LightType::Disk) {
        const float r = l.size.x, da = glm::pi<float>() * r * r / float(n * n);
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < n; ++j) {
                const float rr = r * std::sqrt((float(i) + 0.5f) / float(n));
                const float phi = 2.0f * glm::pi<float>() * (float(j) + 0.5f) / float(n);
                out.push_back({l.position + rr * (std::cos(phi) * tt + std::sin(phi) * b), nrm, da});
            }
        return out;
    }
    const float da = l.size.x * l.size.y / float(n * n);
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) {
            const float u = ((float(i) + 0.5f) / float(n) - 0.5f) * l.size.x;
            const float v = ((float(j) + 0.5f) / float(n) - 0.5f) * l.size.y;
            out.push_back({l.position + u * tt + v * b, nrm, da});
        }
    return out;
}

float ggxSpecCpu(float NdotH, float NdotV, float NdotL, float rough) {
    const float a = std::max(rough * rough, 0.002f), a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / (glm::pi<float>() * d * d);
    const float k = (rough + 1.0f) * (rough + 1.0f) / 8.0f;
    const float G = NdotV / (NdotV * (1.0f - k) + k) * NdotL / (NdotL * (1.0f - k) + k);
    return D * G / std::max(4.0f * NdotV * NdotL, 1e-4f);
}

// White ground (albedo 1, F0 0.04) with a roughness, normal +y.
float areaLightOnGround(const LightDesc& l, glm::vec3 p, glm::vec3 eye, float rough) {
    const glm::vec3 N(0, 1, 0), V = glm::normalize(eye - p);
    const float NdotV = std::max(glm::dot(N, V), 1e-3f);
    double sum = 0.0;
    for (const AreaSample& s : areaSamples(l, 160)) {
        const glm::vec3 d = s.point - p;
        const float d2 = glm::dot(d, d);
        const glm::vec3 L = d / std::sqrt(d2);
        float cosLight = -glm::dot(s.normal, L);
        if (l.twoSided && l.type != LightType::Tube) cosLight = std::abs(cosLight);
        const float NdotL = glm::dot(N, L);
        if (cosLight <= 0.0f || NdotL <= 0.0f) continue;
        const glm::vec3 H = glm::normalize(L + V);
        const float F = 0.04f + 0.96f * std::pow(1.0f - std::clamp(glm::dot(V, H), 0.0f, 1.0f), 5.0f);
        const float brdf =
            (1.0f - F) / glm::pi<float>() + F * ggxSpecCpu(std::max(glm::dot(N, H), 0.0f), NdotV, NdotL, rough);
        sum += double(brdf * NdotL * cosLight * s.area / d2);
    }
    return float(sum) * l.intensity;
}

// Three area lights over a white ground, one of each shape, and a fourth upright one facing the camera that lights
// nothing near the measured points (its range ends 0.5 m from it): the shape that shows its radiance (not behind the
// disk, whose back is black from above).
struct AreaScene {
    std::array<LightDesc, 3> lights;
    LightDesc facing;
    std::array<glm::vec3, 3> points{glm::vec3(-2.5f, 0, 0), glm::vec3(0, 0, 0), glm::vec3(2.5f, 0, 0)};
    glm::vec3 eye{0, 3.5f, 5.0f};
};

AreaScene areaScene() {
    AreaScene a;
    a.lights[0] = {.type = LightType::Rect,
                   .color = glm::vec3(1.0f, 0.9f, 0.8f),
                   .intensity = 4.0f,
                   .position = {-2.5f, 1.5f, 0},
                   .range = 20.0f,
                   .size = {1.0f, 0.5f}};
    a.lights[1] = {.type = LightType::Disk,
                   .color = glm::vec3(0.8f, 0.9f, 1.0f),
                   .intensity = 4.0f,
                   .position = {0, 1.5f, 0},
                   .range = 20.0f,
                   .size = {0.4f, 0.0f}};
    a.lights[2] = {.type = LightType::Tube,
                   .color = glm::vec3(1.0f),
                   .intensity = 10.0f,
                   .position = {2.5f, 1.0f, 0},
                   .range = 20.0f,
                   .size = {1.2f, 0.05f}};
    a.facing = {.type = LightType::Rect,
                .color = glm::vec3(1.0f),
                .intensity = 0.5f,
                .position = {-1.2f, 0.5f, -3.0f},
                .direction = glm::normalize(glm::vec3(1.2f, 3.0f, 8.0f)),
                .range = 0.5f,
                .size = {0.8f, 0.6f}};
    return a;
}

// The mean scene value (green) of the 3 x 3 pixels around a world point.
float meanValue(const std::vector<Rgba8>& pixels, const View& view, glm::vec3 p) {
    const glm::ivec2 c = pixelOf(view, p);
    float v = 0.0f;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) v += sceneValue(at(pixels, c + glm::ivec2(x, y))).g / 9.0f;
    return v;
}

// Where the middle of a pixel's view ray meets the ground (y = 0).
glm::vec3 groundOf(const View& view, glm::ivec2 pixel) {
    const glm::mat4 inverse = glm::inverse(reversedPerspective(view.fovY, 1.0f, view.nearPlane) * view.view);
    const glm::vec2 ndc((float(pixel.x) + 0.5f) / float(kSize) * 2.0f - 1.0f,
                        1.0f - (float(pixel.y) + 0.5f) / float(kSize) * 2.0f);
    const glm::vec4 a = inverse * glm::vec4(ndc, 1.0f, 1.0f), b = inverse * glm::vec4(ndc, 0.5f, 1.0f);
    const glm::vec3 near = glm::vec3(a) / a.w, far = glm::vec3(b) / b.w;
    return near + (far - near) * (near.y / (near.y - far.y));
}

// The lights' integrated green over the same 3 x 3 pixels' ground points (meanValue's).
float meanIntegral(const std::array<LightDesc, 3>& lights, const View& view, glm::vec3 p, glm::vec3 eye, float rough) {
    const glm::ivec2 c = pixelOf(view, p);
    float v = 0.0f;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            for (const LightDesc& l : lights)
                v += areaLightOnGround(l, groundOf(view, c + glm::ivec2(x, y)), eye, rough) * l.color.g / 9.0f;
    return v;
}

} // namespace

// Rect, disk and tube lights on a rough white ground: the raster's LTC shading against the BRDF integrated over each
// light's surface on the CPU, on every backend (no rays involved); the shape of a light shows its radiance.
QUENCH_TEST(renderer_area_lights_match_their_integrals) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(5.0f)));
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 1.0f})});
    const AreaScene a = areaScene();
    for (const LightDesc& l : a.lights) scene.addLight(l);
    scene.addLight(a.facing);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(a.eye, glm::vec3(0));
    const std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(pixels.size() == kSize * kSize, "%zu pixels", pixels.size());
    const char* names[3] = {"rect", "disk", "tube"};
    for (std::size_t i = 0; i < a.points.size(); ++i) {
        const float expected = meanIntegral(a.lights, view, a.points[i], a.eye, 1.0f);
        const float measured = meanValue(pixels, view, a.points[i]);
        std::printf("  under the %s: %.3f, integrated %.3f (%.1f%%)\n", names[i], double(measured), double(expected),
                    double((measured / expected - 1.0f) * 100.0f));
        CHECK(std::abs(measured / expected - 1.0f) < 0.08f, "under the %s: %.3f vs %.3f", names[i], double(measured),
              double(expected));
    }
    const float shape = meanValue(pixels, view, a.facing.position);
    std::printf("  the facing rect's surface %.3f (radiance %.3f)\n", double(shape), double(a.facing.intensity));
    CHECK(std::abs(shape - a.facing.intensity) < 0.03f, "the shape shows its radiance: %.3f", double(shape));
    CHECK(renderer->stats().lights == 4, "%u local lights", renderer->stats().lights);
}

// The shapes of area lights are the scene's own: not in its counts, moved with the light, gone with it; a one-sided
// light sends nothing behind it.
QUENCH_TEST(renderer_area_light_shapes_follow_their_lights) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment e = sunOnly();
    e.fogColor = glm::vec3(0.0f); // the sky below the horizon, behind the panel
    scene.setEnvironment(e);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(5.0f)));
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 1.0f})});
    // A rect facing the camera at the middle of the view, 1 m up; it lights the ground in front of it.
    LightDesc panel{.type = LightType::Rect,
                    .intensity = 0.6f,
                    .position = {0, 1.0f, 0},
                    .direction = {0, 0, 1.0f},
                    .range = 6.0f,
                    .size = {1.0f, 1.0f}};
    const LightId light = scene.addLight(panel);
    CHECK(scene.meshCount() == 1 && scene.materialCount() == 1 && scene.instanceCount() == 1 && scene.lightCount() == 1,
          "counts: %u meshes, %u materials, %u instances, %u lights", scene.meshCount(), scene.materialCount(),
          scene.instanceCount(), scene.lightCount());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 1.0f, 4.0f), glm::vec3(0, 1.0f, 0));
    const glm::vec3 front(0, 0, 1.5f);
    std::vector<Rgba8> pixels = renderOnce(device, *renderer, scene, view, *target);
    const float face = meanValue(pixels, view, panel.position), lit = meanValue(pixels, view, front);
    std::printf("  the panel %.3f, the ground in front %.3f\n", double(face), double(lit));
    CHECK(std::abs(face - panel.intensity) < 0.03f, "the panel shows its radiance: %.3f", double(face));
    CHECK(lit > 0.02f, "the ground in front is lit: %.3f", double(lit));

    // Turned away: its back is a black surface (one-sided) and the ground in front gets nothing; the ground behind it
    // is lit.
    panel.direction = {0, 0, -1.0f};
    scene.setLight(light, panel);
    pixels = renderOnce(device, *renderer, scene, view, *target);
    const float back = sceneValue(at(pixels, pixelOf(view, panel.position))).g;
    const float dark = meanValue(pixels, view, front), lit2 = meanValue(pixels, view, {0, 0, -1.2f});
    std::printf("  turned away: the panel's back %.3f, in front %.3f, behind %.3f\n", double(back), double(dark),
                double(lit2));
    CHECK(back < 0.02f && dark < 0.005f, "nothing toward the camera: %.3f, %.3f", double(back), double(dark));
    CHECK(lit2 > 0.01f, "the ground behind it is lit: %.3f", double(lit2));

    // Two-sided: both faces show the radiance and light the ground.
    panel.twoSided = true;
    scene.setLight(light, panel);
    pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(std::abs(meanValue(pixels, view, panel.position) - panel.intensity) < 0.03f &&
              meanValue(pixels, view, front) > 0.02f,
          "two-sided: %.3f, %.3f", double(meanValue(pixels, view, panel.position)),
          double(meanValue(pixels, view, front)));

    // A point light now: no shape; removed: nothing left.
    scene.setLight(light, {.type = LightType::Point, .intensity = 0.0f, .position = {0, 1.0f, 0}});
    pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(sceneValue(at(pixels, pixelOf(view, panel.position))).g < 0.01f, "no shape for a point light");
    panel.type = LightType::Disk;
    panel.size = {0.5f, 0.0f};
    panel.direction = {0, 0, 1.0f};
    scene.setLight(light, panel);
    pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(std::abs(meanValue(pixels, view, panel.position) - panel.intensity) < 0.03f, "a disk again: %.3f",
          double(meanValue(pixels, view, panel.position)));
    scene.removeLight(light);
    pixels = renderOnce(device, *renderer, scene, view, *target);
    CHECK(sceneValue(at(pixels, pixelOf(view, panel.position))).g < 0.01f, "removed with its light");
    CHECK(scene.meshCount() == 1 && scene.materialCount() == 1 && scene.instanceCount() == 1 && scene.lightCount() == 0,
          "counts: %u meshes, %u materials, %u instances, %u lights", scene.meshCount(), scene.materialCount(),
          scene.instanceCount(), scene.lightCount());
}

// Ray-traced area light shadows: a 1 m box under a 1 m square light shadows the ground below it fully (the umbra is
// 1 m wide), the ground beside that partly (the penumbra of an area: about 40% of the light seen at 1.3 m from the
// middle), the open ground not at all (from 2.5 m on; the filter spreads the penumbra a few pixels past that).
QUENCH_TEST(renderer_ray_traced_area_light_shadows) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.localLightShadows = 1;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "ray-traced local light shadows: "))
        QUENCH_SKIP("no ray tracing: unshadowed area lights");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.6f, 0.6f, 0.6f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    scene.addInstance({.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {0, 1.5f, 0})});
    scene.addLight(
        {.type = LightType::Rect, .intensity = 6.0f, .position = {0, 3.0f, 0}, .range = 12.0f, .size = {1.0f, 1.0f}});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // From the side, so the light's shape and the box do not hide the measured ground.
    const View view = lookAt(glm::vec3(0, 4.0f, 6.0f), glm::vec3(0));
    const glm::vec3 umbra(0, 0, 0), penumbra(1.3f, 0, 0), open(2.9f, 0, 0);
    const std::vector<Rgba8> traced = settle(device, *renderer, scene, view, *target, 24);
    REQUIRE(traced.size() == kSize * kSize, "%zu pixels", traced.size());
    settings.localLightShadows = 0;
    renderer->setSettings(settings);
    const std::vector<Rgba8> unshadowed = settle(device, *renderer, scene, view, *target, 2);
    const float u = meanValue(traced, view, umbra) / meanValue(unshadowed, view, umbra);
    const float p = meanValue(traced, view, penumbra) / meanValue(unshadowed, view, penumbra);
    const float o = meanValue(traced, view, open) / meanValue(unshadowed, view, open);
    std::printf("  lit share under the box %.3f, beside it %.3f, in the open %.3f\n", double(u), double(p), double(o));
    CHECK(u < 0.1f, "the umbra: %.3f", double(u));
    CHECK(p > 0.2f && p < 0.8f, "the penumbra: %.3f", double(p));
    CHECK(o > 0.95f && o < 1.05f, "the open ground: %.3f", double(o));
}

// Area light shadows without ray tracing: the scene of renderer_ray_traced_area_light_shadows with shadow maps (five
// for the one-sided rect). For one flat blocker the soft filter is exact: about 40% of the light is seen at 1.3 m.
// Then a tube light (six maps) standing beside a post as tall as it. Where rays run, the same shadows are traced, and
// the checks hold for them too. Last, with maps only, a spot light beside a rect light: both read in one screen-space
// pass.
QUENCH_TEST(renderer_area_light_shadow_maps) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.localLightShadows = 1;
    settings.localShadowMapSize = 512;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    const bool maps = renderer->effects().localShadowMaps > 0;
    if (!maps && !lightingActive(device, *renderer, "ray-traced local light shadows: "))
        QUENCH_SKIP("no local light shadows on this device");
    std::printf("  %s\n", maps ? "shadow maps" : "ray traced");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(10.0f)));
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
    const MaterialId grey = scene.addMaterial({.baseColor = glm::vec4(0.6f, 0.6f, 0.6f, 1.0f), .roughness = 0.9f});
    scene.addInstance({.mesh = ground, .material = grey});
    const InstanceId blocker =
        scene.addInstance({.mesh = box, .material = grey, .transform = glm::translate(glm::mat4(1.0f), {0, 1.5f, 0})});
    const LightId rect = scene.addLight(
        {.type = LightType::Rect, .intensity = 6.0f, .position = {0, 3.0f, 0}, .range = 12.0f, .size = {1.0f, 1.0f}});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 4.0f, 6.0f), glm::vec3(0));
    const int frames = maps ? 1 : 24;
    const std::vector<Rgba8> shadowed = settle(device, *renderer, scene, view, *target, frames);
    REQUIRE(shadowed.size() == kSize * kSize, "%zu pixels", shadowed.size());
    if (maps)
        CHECK(renderer->stats().localShadowLights == 1 && renderer->stats().localShadowMaps == 5,
              "the rect's five maps: %u lights, %u maps", renderer->stats().localShadowLights,
              renderer->stats().localShadowMaps);
    settings.localLightShadows = 0;
    renderer->setSettings(settings);
    const std::vector<Rgba8> unshadowed = settle(device, *renderer, scene, view, *target, 2);
    const auto share = [&](const std::vector<Rgba8>& a, const std::vector<Rgba8>& b, glm::vec3 p) {
        return meanValue(a, view, p) / meanValue(b, view, p);
    };
    const float u = share(shadowed, unshadowed, {0, 0, 0}), p = share(shadowed, unshadowed, {1.3f, 0, 0});
    std::printf("  rect: lit share under the box %.3f, beside it %.3f\n", double(u), double(p));
    CHECK(u < 0.1f, "the umbra: %.3f", double(u));
    CHECK(p > 0.25f && p < 0.6f, "the penumbra: %.3f", double(p));
    // The open ground around the box's penumbra (it ends 2.5 m from the middle), on several of the maps: no acne, no
    // seams between them.
    float worst = 0.0f;
    for (const glm::vec3 o : {glm::vec3(2.6f, 0, 0), glm::vec3(-2.7f, 0, 0.5f), glm::vec3(0, 0, 2.7f),
                              glm::vec3(1.0f, 0, 3.0f), glm::vec3(-1.2f, 0, 2.8f), glm::vec3(2.7f, 0, -1.5f)}) {
        const float s = share(shadowed, unshadowed, o);
        worst = std::max(worst, std::abs(s - 1.0f));
        CHECK(s > 0.95f && s < 1.05f, "the open ground at (%.1f, %.1f): %.3f", double(o.x), double(o.z), double(s));
    }
    std::printf("  rect: open ground within %.3f of unshadowed\n", double(worst));

    // A tube light standing beside a post: its shadow falls on the ground behind the post, soft along the tube.
    scene.removeLight(rect);
    scene.setTransform(blocker, glm::scale(glm::translate(glm::mat4(1.0f), {0, 0.75f, 0}), {0.6f, 1.5f, 0.6f}));
    const LightId tube = scene.addLight({.type = LightType::Tube,
                                         .intensity = 20.0f,
                                         .position = {-1.5f, 1.0f, 0.0f},
                                         .range = 8.0f,
                                         .size = {1.0f, 0.03f},
                                         .tangent = glm::vec3(0, 1, 0)});
    settings.localLightShadows = 1;
    renderer->setSettings(settings);
    const std::vector<Rgba8> tubeShadowed = settle(device, *renderer, scene, view, *target, frames);
    if (maps)
        CHECK(renderer->stats().localShadowLights == 1 && renderer->stats().localShadowMaps == 6,
              "the tube's six maps: %u lights, %u maps", renderer->stats().localShadowLights,
              renderer->stats().localShadowMaps);
    settings.localLightShadows = 0;
    renderer->setSettings(settings);
    const std::vector<Rgba8> tubeOpen = settle(device, *renderer, scene, view, *target, 2);
    const float behind = share(tubeShadowed, tubeOpen, {0.9f, 0, 0}),
                side = share(tubeShadowed, tubeOpen, {0, 0, 1.2f});
    std::printf("  tube: lit share behind the post %.3f, beside it %.3f\n", double(behind), double(side));
    CHECK(behind < 0.1f, "behind the post: %.3f", double(behind));
    CHECK(side > 0.95f && side < 1.05f, "beside the post: %.3f", double(side));
    if (!maps) return;

    // A spot light beside an area light with maps: its map is read in the same screen-space pass.
    scene.removeLight(tube);
    scene.addLight({.type = LightType::Rect,
                    .intensity = 2.0f,
                    .position = {0, 3.0f, -6.0f},
                    .range = 12.0f,
                    .size = {1.0f, 1.0f}});
    scene.addLight({.type = LightType::Spot,
                    .intensity = 20.0f,
                    .position = {2.0f, 1.2f, 0.0f},
                    .direction = glm::normalize(glm::vec3(-1.0f, -0.5f, 0.0f)),
                    .range = 6.0f,
                    .innerAngle = 0.5f,
                    .outerAngle = 0.6f});
    settings.localLightShadows = 2;
    renderer->setSettings(settings);
    const std::vector<Rgba8> spotShadowed = settle(device, *renderer, scene, view, *target, frames);
    CHECK(renderer->stats().localShadowLights == 2 && renderer->stats().localShadowMaps == 6,
          "the rect's five maps and the spot's: %u lights, %u maps", renderer->stats().localShadowLights,
          renderer->stats().localShadowMaps);
    settings.localLightShadows = 0;
    renderer->setSettings(settings);
    const std::vector<Rgba8> spotOpen = settle(device, *renderer, scene, view, *target, 2);
    const float spotBehind = share(spotShadowed, spotOpen, {-0.9f, 0, 0});
    const float spotSide = share(spotShadowed, spotOpen, {1.0f, 0, -1.0f});
    std::printf("  spot: lit share behind the post %.3f, beside it %.3f\n", double(spotBehind), double(spotSide));
    CHECK(spotBehind < 0.3f, "behind the post: %.3f", double(spotBehind));
    CHECK(spotSide > 0.95f && spotSide < 1.05f, "beside the post: %.3f", double(spotSide));
}

// The path tracer and the raster agree on area lights: the scene of renderer_area_lights_match_their_integrals traced
// with next-event estimation on the lights and MIS against BRDF samples that hit their shapes.
QUENCH_TEST(renderer_path_tracer_area_lights) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.pathTracer = true;
    settings.pathBounces = 2;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "path tracer: ")) QUENCH_SKIP("no ray tracing: no path tracer");
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(5.0f)));
    // A smoother ground than the raster test's, so BRDF samples hit the shapes too and MIS weighs both.
    const float rough = 0.5f;
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = rough})});
    const AreaScene a = areaScene();
    for (const LightDesc& l : a.lights) scene.addLight(l);
    scene.addLight(a.facing);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(a.eye, glm::vec3(0));
    const std::vector<Rgba8> traced = settle(device, *renderer, scene, view, *target, 256);
    REQUIRE(traced.size() == kSize * kSize, "%zu pixels", traced.size());
    settings.pathTracer = false;
    renderer->setSettings(settings);
    const std::vector<Rgba8> raster = settle(device, *renderer, scene, view, *target, 1);
    const char* names[3] = {"rect", "disk", "tube"};
    for (std::size_t i = 0; i < a.points.size(); ++i) {
        const float expected = meanIntegral(a.lights, view, a.points[i], a.eye, rough);
        const float t = meanValue(traced, view, a.points[i]), r = meanValue(raster, view, a.points[i]);
        std::printf("  under the %s: path traced %.3f, raster %.3f, integrated %.3f\n", names[i], double(t), double(r),
                    double(expected));
        CHECK(std::abs(t / expected - 1.0f) < 0.08f, "path traced under the %s: %.3f vs %.3f", names[i], double(t),
              double(expected));
        CHECK(std::abs(r / expected - 1.0f) < 0.12f, "raster under the %s: %.3f vs %.3f", names[i], double(r),
              double(expected));
    }
    const float shape = meanValue(traced, view, a.facing.position);
    std::printf("  the facing rect's surface: path traced %.3f, raster %.3f\n", double(shape),
                double(meanValue(raster, view, a.facing.position)));
    CHECK(std::abs(shape - a.facing.intensity) < 0.03f, "the path tracer shows its radiance: %.3f", double(shape));
}

namespace {

// The extent (pixels) of a highlight along a row and a column through its peak: pixels above half the peak.
glm::ivec2 highlightExtent(const std::vector<Rgba8>& pixels, glm::ivec2 c) {
    const float peak = sceneValue(at(pixels, c)).g;
    glm::ivec2 n(0);
    for (int i = 0; i < int(kSize); ++i) {
        if (sceneValue(at(pixels, {i, c.y})).g > 0.5f * peak) ++n.x;
        if (sceneValue(at(pixels, {c.x, i})).g > 0.5f * peak) ++n.y;
    }
    return n;
}

} // namespace

// Anisotropic GGX: a point light's highlight on brushed metal stretches along the anisotropy direction (the plane's
// tangent, +x, turned by the rotation), in the raster and in the path tracer.
QUENCH_TEST(renderer_anisotropic_highlight_stretches) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId plate = addMesh(scene, planeMesh(glm::vec2(5.0f)));
    MaterialDesc brushed{.baseColor = glm::vec4(0.9f, 0.9f, 0.9f, 1.0f), .roughness = 0.3f, .metallic = 1.0f};
    const MaterialId isotropic = scene.addMaterial(brushed);
    brushed.anisotropy = 0.8f;
    const MaterialId alongX = scene.addMaterial(brushed);
    brushed.anisotropyRotation = glm::half_pi<float>();
    const MaterialId alongZ = scene.addMaterial(brushed);
    const InstanceId instance = scene.addInstance({.mesh = plate, .material = isotropic});
    scene.addLight({.type = LightType::Point, .intensity = 6.0f, .position = {0, 3.0f, 0}, .range = 20.0f});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0, 4.0f, 0.01f), glm::vec3(0), glm::vec3(0, 0, -1));
    const glm::ivec2 c = pixelOf(view, glm::vec3(0));
    const auto extent = [&](MaterialId m, int frames) {
        scene.setInstanceMaterial(instance, m);
        return highlightExtent(settle(device, *renderer, scene, view, *target, frames), c);
    };
    const glm::ivec2 iso = extent(isotropic, 1), x = extent(alongX, 1), z = extent(alongZ, 1);
    std::printf("  highlight width x height (pixels): isotropic %d x %d, along x %d x %d, rotated %d x %d\n", iso.x,
                iso.y, x.x, x.y, z.x, z.y);
    CHECK(std::abs(iso.x - iso.y) <= 2, "isotropic: round");
    CHECK(x.x > x.y * 3 / 2 && z.y > z.x * 3 / 2, "stretched along the direction: %d x %d, %d x %d", x.x, x.y, z.x,
          z.y);

    settings.pathTracer = true;
    renderer->setSettings(settings);
    if (!renderer->effects().pathTracer) QUENCH_SKIP("no ray tracing: no path tracer");
    const glm::ivec2 px = extent(alongX, 64), pz = extent(alongZ, 64);
    std::printf("  path traced: along x %d x %d, rotated %d x %d\n", px.x, px.y, pz.x, pz.y);
    CHECK(px.x > px.y * 3 / 2 && pz.y > pz.x * 3 / 2, "path traced, stretched: %d x %d, %d x %d", px.x, px.y, pz.x,
          pz.y);
    CHECK(std::abs(px.x - x.x) * 5 <= x.x + 5 && std::abs(px.y - x.y) * 5 <= x.y + 5,
          "as wide as the raster's: %d x %d", px.x, px.y);
}

// More lights than a pixel should shade: 40 small point lights over a ground. The screen's tiles let a surface
// shade only the lights that reach it, and the picture is the one with every pixel shading every light; a frame
// takes at most 64 lights, the nearest.
QUENCH_TEST(renderer_many_lights_by_screen_tiles) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(8.0f)));
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 1.0f})});
    // 8 x 5 lamps 1.2 m apart, 0.5 m up, each reaching 1.1 m: neighbours overlap a little.
    std::vector<LightId> lamps;
    for (int z = 0; z < 5; ++z)
        for (int x = 0; x < 8; ++x)
            lamps.push_back(scene.addLight({.type = LightType::Point,
                                            .color = glm::vec3(0.3f + 0.1f * float(x), 1.0f, 0.3f + 0.15f * float(z)),
                                            .intensity = 0.6f,
                                            .position = {(float(x) - 3.5f) * 1.2f, 0.5f, (float(z) - 2.0f) * 1.2f},
                                            .range = 1.1f,
                                            .castsShadows = false}));
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0.0f, 9.0f, 6.5f), glm::vec3(0.0f));

    const std::vector<Rgba8> tiled = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(tiled.size() == kSize * kSize, "%zu pixels", tiled.size());
    const RenderStats withTiles = renderer->stats();
    CHECK(withTiles.lights == 40, "%u lights", withTiles.lights);

    settings.lightTiles = false;
    renderer->setSettings(settings);
    const std::vector<Rgba8> all = renderOnce(device, *renderer, scene, view, *target);
    const RenderStats withoutTiles = renderer->stats();
    CHECK(withoutTiles.lightTileRefs == 40u * 240u, "every light in every tile: %u", withoutTiles.lightTileRefs);
    CHECK(withTiles.lightTileRefs * 4 < withoutTiles.lightTileRefs, "tiles keep under a quarter: %u of %u",
          withTiles.lightTileRefs, withoutTiles.lightTileRefs);
    std::printf("  lights per tile: %.1f with tiles, %.0f without\n", double(withTiles.lightTileRefs) / 240.0,
                double(withoutTiles.lightTileRefs) / 240.0);

    // The same picture, pixel for pixel: no tile misses a light that reaches it.
    int different = 0, lit = 0, dark = 0;
    for (std::size_t i = 0; i < tiled.size(); ++i) {
        if (tiled[i].r != all[i].r || tiled[i].g != all[i].g || tiled[i].b != all[i].b) ++different;
        if (sum(all[i]) > 60) ++lit;
        if (sum(all[i]) < 6) ++dark;
    }
    CHECK(different == 0, "%d pixels differ between tiles and all lights", different);
    CHECK(lit > 300 && dark > 300, "the lamps light a part of the picture: %d lit, %d dark", lit, dark);
    // Under a lamp its own colour: the first is the least red and blue, the last the most.
    const Rgba8 first = at(all, pixelOf(view, glm::vec3(-4.2f, 0.0f, -2.4f)));
    const Rgba8 last = at(all, pixelOf(view, glm::vec3(4.2f, 0.0f, 2.4f)));
    CHECK(first.g > first.r && last.r > first.r + 20, "colours by lamp: first %d %d %d, last %d %d %d", first.r,
          first.g, first.b, last.r, last.g, last.b);

    // 70 lights in view: the nearest 64 are used.
    for (int i = 0; i < 30; ++i)
        scene.addLight({.type = LightType::Point,
                        .color = glm::vec3(1.0f),
                        .intensity = 0.2f,
                        .position = {(float(i % 10) - 4.5f) * 0.9f, 0.4f, -4.5f - 0.5f * float(i / 10)},
                        .range = 0.8f,
                        .castsShadows = false});
    settings.lightTiles = true;
    renderer->setSettings(settings);
    renderOnce(device, *renderer, scene, view, *target);
    CHECK(renderer->stats().lights == 64, "%u lights of 70", renderer->stats().lights);
}

// A lamp's image beyond its light's range (LightDesc::highlightRange): a lamp 1 m over a smooth floor, whose light
// ends 1.5 m from it, shows where the floor mirrors it toward the camera, 3.6 m from it, as a streak toward the
// viewer, and nowhere else; not on a rough floor and not past the image's own range. Reflection rays, of the screen
// and traced, pass the lamp's glowing shape, which they would show a second time.
QUENCH_TEST(renderer_lamp_image_beyond_its_range) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MaterialId wet = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.2f});
    const MaterialId dry = scene.addMaterial({.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .roughness = 0.8f});
    const InstanceId floor = scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(10.0f))), .material = wet});
    LightDesc lamp{.type = LightType::Point,
                   .color = glm::vec3(1.0f),
                   .intensity = 4.0f,
                   .position = {0, 1.0f, -4.0f},
                   .range = 1.5f,
                   .castsShadows = false,
                   .sourceRadius = 0.1f};
    const LightId light = scene.addLight(lamp);
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // The eye as high as the lamp: the floor mirrors it halfway between them.
    const View view = lookAt(glm::vec3(0, 1.0f, 3.0f), glm::vec3(0, 0, -1.0f));
    const glm::ivec2 mirror = pixelOf(view, {0, 0, -0.5f}), beside = pixelOf(view, {2.0f, 0, -0.5f}),
                     under = pixelOf(view, {0, 0, -4.0f});

    const std::vector<Rgba8> plain = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(plain.size() == kSize * kSize, "%zu pixels", plain.size());
    CHECK(renderer->stats().lampImages == 0, "no lamp draws its image: %u", renderer->stats().lampImages);
    CHECK(sum(at(plain, mirror)) < 6, "past the light's range the floor is dark: %d", sum(at(plain, mirror)));
    CHECK(sum(at(plain, under)) > 30, "the light under the lamp: %d", sum(at(plain, under)));

    lamp.highlightRange = 10.0f;
    scene.setLight(light, lamp);
    const std::vector<Rgba8> imaged = renderOnce(device, *renderer, scene, view, *target);
    const glm::ivec2 streak = highlightExtent(imaged, mirror);
    std::printf("  the lamp's image: %d at the mirror point (%d without), %d beside it, %d x %d pixels; under the "
                "lamp %d (%d without)\n",
                sum(at(imaged, mirror)), sum(at(plain, mirror)), sum(at(imaged, beside)), streak.x, streak.y,
                sum(at(imaged, under)), sum(at(plain, under)));
    CHECK(renderer->stats().lampImages == 1, "one lamp draws its image: %u", renderer->stats().lampImages);
    CHECK(sum(at(imaged, mirror)) > 300, "the lamp shows in the floor: %d", sum(at(imaged, mirror)));
    CHECK(sum(at(imaged, beside)) < 6, "and only around the mirror point: %d", sum(at(imaged, beside)));
    CHECK(streak.y > streak.x, "a streak toward the viewer: %d x %d", streak.x, streak.y);
    CHECK(std::abs(sum(at(imaged, under)) - sum(at(plain, under))) <= 6, "the light itself is the same: %d and %d",
          sum(at(imaged, under)), sum(at(plain, under)));

    // A rough floor shows no lamp, and a smooth one none past the image's range.
    scene.setInstanceMaterial(floor, dry);
    const std::vector<Rgba8> rough = renderOnce(device, *renderer, scene, view, *target);
    CHECK(sum(at(rough, mirror)) < 6, "a rough floor: %d", sum(at(rough, mirror)));
    scene.setInstanceMaterial(floor, wet);
    lamp.highlightRange = 3.0f;
    scene.setLight(light, lamp);
    const std::vector<Rgba8> near = renderOnce(device, *renderer, scene, view, *target);
    CHECK(sum(at(near, mirror)) < 6, "past the image's range: %d", sum(at(near, mirror)));

    // The image is as bright as the lamp's surface glows, where the game names that: a quarter of what the light's
    // intensity says of a sphere of 0.1 m, 4 / (pi 0.01).
    lamp.highlightRange = 10.0f;
    lamp.highlightRadiance = glm::vec3(4.0f / (glm::pi<float>() * 0.01f) / 4.0f);
    scene.setLight(light, lamp);
    const std::vector<Rgba8> dim = renderOnce(device, *renderer, scene, view, *target);
    // Within the light's range the image takes the place of the light's own highlight: a lamp that does not glow
    // leaves the floor its diffuse light alone.
    lamp.range = 20.0f;
    lamp.highlightRange = 0.0f;
    scene.setLight(light, lamp);
    const std::vector<Rgba8> lit = renderOnce(device, *renderer, scene, view, *target);
    lamp.highlightRange = 30.0f;
    lamp.highlightRadiance = glm::vec3(0.0f);
    scene.setLight(light, lamp);
    const std::vector<Rgba8> black = renderOnce(device, *renderer, scene, view, *target);
    std::printf("  a quarter of the glow: %d at the mirror point; within the light's range: %d with the light's own "
                "highlight, %d with the image of a lamp that does not glow\n",
                sum(at(dim, mirror)), sum(at(lit, mirror)), sum(at(black, mirror)));
    CHECK(sum(at(dim, mirror)) > 30 && sum(at(dim, mirror)) < sum(at(imaged, mirror)) - 60,
          "a dimmer lamp, a dimmer image: %d and %d", sum(at(dim, mirror)), sum(at(imaged, mirror)));
    CHECK(sum(at(lit, mirror)) > 300, "the light's own highlight within its range: %d", sum(at(lit, mirror)));
    CHECK(sum(at(black, mirror)) < sum(at(lit, mirror)) / 2, "the image in its place: %d and %d",
          sum(at(black, mirror)), sum(at(lit, mirror)));
    lamp.highlightRadiance = glm::vec3(-1.0f);

    // The lamp's globe, a red glow around a green lamp, over a mirror: reflections of the screen show the globe
    // while the lamp draws no image, and only the lamp's own image when it does. Traced ones the same.
    scene.setInstanceMaterial(floor,
                              scene.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 0.05f, .metallic = 1.0f}));
    scene.addInstance({.mesh = addMesh(scene, boxMesh(glm::vec3(0.3f))),
                       .material = scene.addMaterial(
                           {.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), .emissive = glm::vec3(4.0f, 0.0f, 0.0f)}),
                       .transform = glm::translate(glm::mat4(1.0f), {0, 1.0f, -2.0f}),
                       .castsShadows = false});
    lamp.color = glm::vec3(0.0f, 1.0f, 0.0f);
    lamp.position = {0, 1.0f, -2.0f};
    lamp.range = 0.5f;
    lamp.sourceRadius = 0.3f;
    const glm::ivec2 image = pixelOf(view, {0, -1.0f, -2.0f});
    const auto reflected = [&](Reflections reflections, float highlightRange, int frames) {
        settings.reflections = reflections;
        renderer->setSettings(settings);
        lamp.highlightRange = highlightRange;
        scene.setLight(light, lamp);
        return at(settle(device, *renderer, scene, view, *target, frames), image);
    };
    const Rgba8 globe = reflected(Reflections::ScreenSpace, 0.0f, 3);
    if (renderer->effects().reflections != Reflections::ScreenSpace) {
        std::printf("  no depth buffer to sample: no reflections of the screen\n");
        return;
    }
    const Rgba8 own = reflected(Reflections::ScreenSpace, 12.0f, 3);
    std::printf("  in the mirror, reflections of the screen: the globe %d %d %d, with the lamp's image %d %d %d\n",
                globe.r, globe.g, globe.b, own.r, own.g, own.b);
    CHECK(globe.r > 150 && globe.g < 40, "the globe's red in the mirror: %d %d %d", globe.r, globe.g, globe.b);
    CHECK(own.g > 150 && own.r < 40, "the lamp's green alone: %d %d %d", own.r, own.g, own.b);

    const Rgba8 tracedGlobe = reflected(Reflections::RayTraced, 0.0f, 16);
    if (renderer->effects().reflections != Reflections::RayTraced) {
        std::printf("  no ray tracing: no traced reflections\n");
        return;
    }
    const Rgba8 tracedOwn = reflected(Reflections::RayTraced, 12.0f, 16);
    std::printf("  traced reflections: the globe %d %d %d, with the lamp's image %d %d %d\n", tracedGlobe.r,
                tracedGlobe.g, tracedGlobe.b, tracedOwn.r, tracedOwn.g, tracedOwn.b);
    CHECK(tracedGlobe.r > 150 && tracedGlobe.g < 40, "traced, the globe's red: %d %d %d", tracedGlobe.r, tracedGlobe.g,
          tracedGlobe.b);
    CHECK(tracedOwn.g > 150 && tracedOwn.r < 40, "traced, the lamp's green alone: %d %d %d", tracedOwn.r, tracedOwn.g,
          tracedOwn.b);

    // What stands between the floor and the lamp hides the image, in a frame that traces rays: a board halfway.
    scene.addInstance({.mesh = addMesh(scene, boxMesh(glm::vec3(1.2f, 0.5f, 0.05f))),
                       .material = scene.addMaterial({.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)}),
                       .transform = glm::translate(glm::mat4(1.0f), {0, 0.6f, -1.0f})});
    const Rgba8 hidden = reflected(Reflections::RayTraced, 12.0f, 16);
    settings.lampImageShadows = false;
    const Rgba8 unshadowed = reflected(Reflections::RayTraced, 12.0f, 16);
    std::printf("  a board between the floor and the lamp: %d %d %d, without the image's shadow %d %d %d\n", hidden.r,
                hidden.g, hidden.b, unshadowed.r, unshadowed.g, unshadowed.b);
    CHECK(hidden.g < 60, "the board hides the lamp's image: %d %d %d", hidden.r, hidden.g, hidden.b);
    CHECK(unshadowed.g > 150, "without the shadow the image shows through it: %d %d %d", unshadowed.r, unshadowed.g,
          unshadowed.b);
}

// Decals: a dark disc laid on a lit white ground darkens the ground under it and nothing beside it; it fades out at
// the end of its life and is gone; one more than the capacity replaces the oldest; nothing is left in the scene.
QUENCH_TEST(renderer_decals_mark_fade_and_recycle) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Scene scene(device);
    Environment e = sunOnly();
    e.skyAmbient = e.groundAmbient = glm::vec3(0.6f); // an even light from everywhere
    scene.setEnvironment(e);
    const MeshId ground = addMesh(scene, planeMesh(glm::vec2(6.0f)));
    scene.addInstance(
        {.mesh = ground, .material = scene.addMaterial({.baseColor = glm::vec4(1.0f), .roughness = 1.0f})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt(glm::vec3(0.0f, 8.0f, 0.01f), glm::vec3(0.0f));
    const std::uint32_t instancesBefore = scene.instanceCount();
    {
        Decals decals(scene, 4);
        const std::vector<Rgba8> bare = renderOnce(device, *renderer, scene, view, *target);
        const glm::ivec2 under = pixelOf(view, glm::vec3(0.0f)), beside = pixelOf(view, glm::vec3(2.5f, 0.0f, 0.0f));
        const DecalId mark = decals.add({.position = glm::vec3(0.0f),
                                         .size = glm::vec2(2.0f),
                                         .shape = DecalShape::Disc,
                                         .color = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f),
                                         .life = 1.0f,
                                         .fade = 1.0f});
        REQUIRE(mark != 0, "no decal");
        CHECK(decals.count() == 1 && scene.instanceCount() == instancesBefore + 1, "%u decals, %u instances",
              decals.count(), scene.instanceCount());
        const std::vector<Rgba8> marked = renderOnce(device, *renderer, scene, view, *target);
        std::printf("  ground %d, under the decal %d, beside it %d\n", sum(at(bare, under)), sum(at(marked, under)),
                    sum(at(marked, beside)));
        CHECK(sum(at(bare, under)) > 300, "the ground is lit: %d", sum(at(bare, under)));
        // A black surface still mirrors a little of the light around it.
        CHECK(sum(at(marked, under)) < 70, "black under the decal: %d", sum(at(marked, under)));
        CHECK(std::abs(sum(at(marked, beside)) - sum(at(bare, beside))) <= 3, "unchanged beside it: %d, %d",
              sum(at(marked, beside)), sum(at(bare, beside)));

        // Halfway through its fade it is half there; after it, gone.
        decals.update(1.5f);
        CHECK(std::abs(decals.opacity(mark) - 0.5f) < 0.01f, "opacity %f", double(decals.opacity(mark)));
        const std::vector<Rgba8> fading = renderOnce(device, *renderer, scene, view, *target);
        CHECK(sum(at(fading, under)) > sum(at(marked, under)) + 60 &&
                  sum(at(fading, under)) < sum(at(bare, under)) - 60,
              "half faded: %d", sum(at(fading, under)));
        decals.update(0.6f);
        CHECK(decals.count() == 0 && scene.instanceCount() == instancesBefore, "%u decals, %u instances",
              decals.count(), scene.instanceCount());

        // Five into a capacity of four: the first is replaced. Every shape is made.
        std::vector<DecalId> ids;
        for (int i = 0; i < 5; ++i)
            ids.push_back(decals.add({.position = glm::vec3(float(i) - 2.0f, 0.0f, 2.0f),
                                      .rotation = 0.5f * float(i),
                                      .shape = DecalShape(i),
                                      .color = glm::vec4(1.0f, 0.2f, 0.1f, 0.9f)}));
        CHECK(decals.count() == 4, "%u decals", decals.count());
        CHECK(decals.opacity(ids[0]) == 0.0f && decals.opacity(ids[4]) > 0.8f, "the oldest went: %f, %f",
              double(decals.opacity(ids[0])), double(decals.opacity(ids[4])));
        // On a wall: no crash and an instance more (its picture is the demo's to show).
        decals.remove(ids[1]);
        CHECK(decals.add({.position = {0.0f, 1.0f, -3.0f}, .normal = {0.0f, 0.0f, 1.0f}, .shape = DecalShape::Stripes}),
              "no decal on a wall");
        renderOnce(device, *renderer, scene, view, *target);
        CHECK(decals.count() == 4, "%u decals", decals.count());
    }
    CHECK(scene.instanceCount() == instancesBefore, "%u instances left", scene.instanceCount());
}

// ---------------------------------------------------------------- screen probes, coats, the eye, glare, walls

namespace {

// Entries and hits of the tests' leaf (shaders/leaf.hlsl).
Result<SurfaceId> addLeaf(Renderer& renderer) {
    return renderer.addSurface({.vertexShader = shaders::render_leaf.find("surface_vs"),
                                .fragmentShader = shaders::render_leaf.find("surface_fs"),
                                .gbufferShader = shaders::render_leaf.find("surface_gbuffer_fs"),
                                .name = "leaf"});
}

float meanGreen(const std::vector<Rgba8>& pixels) {
    float sum = 0.0f;
    for (const Rgba8& c : pixels) sum += float(c.g);
    return sum / float(std::max(pixels.size(), std::size_t(1)));
}

} // namespace

// The probes' rays find a red panel that the camera cannot see. Beyond RenderSettings::indirectRange the floor keeps
// the environment's light, here none.
QUENCH_TEST(renderer_screen_probes_find_hidden_light) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.indirectLight = IndirectLight::Gather;
    settings.probeSpacing = 0.5f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().indirectLight != IndirectLight::Gather) {
        CHECK(!device.caps().rayTracing, "ray tracing on the device, no screen probes");
        QUENCH_SKIP("requires ray tracing");
    }
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(4.0f))),
                       .material = scene.addMaterial({.baseColor = glm::vec4(.8f), .roughness = 1})});
    scene.addInstance({.mesh = addMesh(scene, boxMesh({.32f, .56f, .76f})),
                       .material = scene.addMaterial({.baseColor = glm::vec4(0, 0, 0, 1), .emissive = {3, 0, 0}}),
                       .transform = glm::translate(glm::mat4(1), {1.25f, .56f, 0})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt({0, 1.35f, 0}, {0, 0, 0}, {0, 0, -1});
    view.probeCenter = glm::vec3(0, .5f, 0);
    REQUIRE(pixelOf(view, {1.25f - .32f, 0, 0}).x > int(kSize), "the panel is visible");
    const glm::ivec2 near = pixelOf(view, {.36f, 0, 0}), far = pixelOf(view, {-.52f, 0, 0});
    // Even while the spatial filter has its widest reach the panel must light this end more than the other.
    const auto first = renderOnce(device, *renderer, scene, view, *target);
    REQUIRE(first.size() == kSize * kSize, "first view of the floor");
    const Rgba8 start = at(first, near), end = at(first, far);
    std::printf("  first view of the hidden panel: near %d, far %d\n", start.r, end.r);
    CHECK(start.r > end.r + 10, "lost the falloff from the panel: %d, %d", start.r, end.r);
    const std::vector<Rgba8> lit = settle(device, *renderer, scene, view, *target, 23);
    const Rgba8 a = at(lit, near), b = at(lit, far);
    std::printf("  hidden panel: near %d %d %d, far %d, %u rays\n", a.r, a.g, a.b, b.r, renderer->stats().gatherRays);
    CHECK(renderer->stats().gatherRays > 0, "no rays");
    CHECK(a.r > 40 && a.r > a.g + 30 && a.r > b.r + 10, "the panel lights the floor: %d %d %d, %d", a.r, a.g, a.b, b.r);
    settings.indirectRange = 1.0f; // the eye is 1.35 m up
    renderer->setSettings(settings);
    const Rgba8 outside = at(settle(device, *renderer, scene, view, *target, 4), near);
    CHECK(sum(outside) < 6, "beyond the range the environment's light: %d", sum(outside));
}

// Only skylight reaches the floor. The whole pane is behind the camera. Its two faces together pass half the
// green and a quarter of the red. An opaque emitter on the near side of the glass keeps its own colour.
QUENCH_TEST(renderer_diffuse_light_through_glass) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.indirectLight = IndirectLight::Gather;
    settings.probeSpacing = 0.5f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().indirectLight != IndirectLight::Gather) QUENCH_SKIP("requires ray tracing");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyZenith = e.skyHorizon = e.skyGround = glm::vec3(1);
    e.fogColor = glm::vec3(1.0f / 0.85f);
    scene.setEnvironment(e);
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(20))),
                       .material = scene.addMaterial({.baseColor = {.8f, .8f, .8f, 1}, .roughness = 1})});
    const MeshId sheet = addMesh(scene, boxMesh({40, .01f, 40}));
    scene.addInstance({.mesh = sheet,
                       .material = scene.addMaterial(
                           {.baseColor = {0, 1, 1, .5f}, .blend = BlendMode::AlphaBlend, .doubleSided = true}),
                       .transform = kPanelPlace});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt({0, 1, 0}, {0, 0, 0}, {0, 0, -1});
    view.probeCenter = glm::vec3(0, .5f, 0);
    const auto floorLight = [&](IndirectLight mode) {
        settings.indirectLight = mode;
        renderer->setSettings(settings);
        const auto pixels = settle(device, *renderer, scene, view, *target, 32);
        glm::vec3 light(0);
        for (int y = 24; y < 40; ++y)
            for (int x = 24; x < 40; ++x) light += sceneValue(at(pixels, {x, y}));
        return light / 256.f;
    };
    for (const auto mode : {IndirectLight::Probes, IndirectLight::RayTraced, IndirectLight::Gather}) {
        const glm::vec3 light = floorLight(mode);
        CHECK(std::abs(light.g - .4f) < .09f && std::abs(light.r - .2f) < .06f,
              "mode %d through two faces of one pane: red %.3f green %.3f", int(mode), double(light.r),
              double(light.g));
    }
    scene.addInstance({.mesh = sheet,
                       .material = scene.addMaterial({.baseColor = {0, 0, 0, 1}, .emissive = glm::vec3(1)}),
                       .transform = glm::translate(glm::mat4(1), {0, 1.5f, 0})});
    // This is a new room. Do not mix in the preceding room's tinted probe history.
    view.cut = true;
    renderOnce(device, *renderer, scene, view, *target);
    view.cut = false;
    const glm::vec3 near = floorLight(IndirectLight::Gather);
    CHECK(near.g > .65f && std::abs(near.r - near.g) < .04f, "nearer than the pane: red %.3f green %.3f",
          double(near.r), double(near.g));
}

// The probes stand on other pixels in every frame, and the light on what stands still must not show it: a floor and a
// ball under a black roof that take the sky's light past its edges.
QUENCH_TEST(renderer_screen_probes_hold_still) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.indirectLight = IndirectLight::Gather;
    settings.probeSpacing = 0.5f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().indirectLight != IndirectLight::Gather) QUENCH_SKIP("requires ray tracing");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyZenith = e.skyHorizon = e.skyGround = glm::vec3(1.0f);
    e.fogColor = glm::vec3(1.0f / 0.85f); // skyRadiance's below-horizon blend
    scene.setEnvironment(e);
    const MaterialId light = scene.addMaterial({.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1), .roughness = 1});
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(20.0f))), .material = light});
    scene.addInstance({.mesh = addMesh(scene, sphereMesh(0.4f)),
                       .material = light,
                       .transform = glm::translate(glm::mat4(1.0f), {0, 0.4f, 0.6f})});
    scene.addInstance({.mesh = addMesh(scene, boxMesh(glm::vec3(3.0f, 0.05f, 3.0f))),
                       .material = scene.addMaterial({.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1), .roughness = 1}),
                       .transform = glm::translate(glm::mat4(1.0f), {0, 1.2f, 0})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt(glm::vec3(0, 0.7f, 4.0f), glm::vec3(0, 0.2f, 0));
    view.probeCenter = glm::vec3(0, 1.0f, 0);
    const glm::ivec2 from = pixelOf(view, {-1.2f, 0, 1.4f}), to = pixelOf(view, {1.2f, 0.75f, 0.6f});
    std::vector<Rgba8> before = settle(device, *renderer, scene, view, *target, 90);
    double mean = 0.0, step = 0.0;
    int count = 0;
    for (int frame = 0; frame < 12; ++frame) {
        const std::vector<Rgba8> now = settle(device, *renderer, scene, view, *target, 1);
        for (int y = std::min(from.y, to.y); y <= std::max(from.y, to.y); ++y)
            for (int x = std::min(from.x, to.x); x <= std::max(from.x, to.x); ++x, ++count) {
                const float v = sceneValue(at(now, {x, y})).g;
                mean += double(v);
                step += double(std::abs(v - sceneValue(at(before, {x, y})).g));
            }
        before = now;
    }
    REQUIRE(count > 0 && mean > 0.0, "%d pixels", count);
    std::printf("  under the roof %.4f, its change from frame to frame %.2f%%\n", mean / count, 100.0 * step / mean);
    CHECK(mean / count > 0.05, "it has the sky's light: %.4f", mean / count);
    CHECK(step < 0.01 * mean, "it jumps from frame to frame by %.2f%%", 100.0 * step / mean);
}

// Turn from the underside of a black roof to the smooth floor below. Only sky past the edges lights it.
// The first view of the floor has no screen history. It must not be covered in spots until the rays add up.
QUENCH_TEST(renderer_screen_probes_after_turn) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.indirectLight = IndirectLight::Gather;
    settings.probeSpacing = 0.5f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().indirectLight != IndirectLight::Gather) QUENCH_SKIP("requires ray tracing");
    Scene scene(device);
    Environment e = sunOnly();
    e.skyZenith = e.skyHorizon = e.skyGround = glm::vec3(1);
    e.fogColor = glm::vec3(1.0f / 0.85f);
    scene.setEnvironment(e);
    scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(20))),
                       .material = scene.addMaterial({.baseColor = {.8f, .8f, .8f, 1}, .roughness = 1})});
    scene.addInstance({.mesh = addMesh(scene, boxMesh({3, .05f, 3})),
                       .material = scene.addMaterial({.baseColor = {0, 0, 0, 1}, .roughness = 1}),
                       .transform = glm::translate(glm::mat4(1), {0, 1.2f, 0})});
    constexpr int kSide = 128;
    auto target = device.createTexture({.format = gpu::TextureFormat::Rgba8Unorm,
                                        .usage = gpu::TextureUsage::ColorTarget,
                                        .width = kSide,
                                        .height = kSide,
                                        .name = "floor under a roof"});
    REQUIRE(target, "%s", target.error().c_str());
    View roof = lookAt({0, 1, 0}, {0, 2, 0}, {0, 0, 1});
    View floor = lookAt({0, 1, 0}, {0, 0, 0}, {0, 0, -1});
    roof.probeCenter = floor.probeCenter = glm::vec3(0, .5f, 0);
    settle(device, *renderer, scene, roof, *target, 8);
    const auto first = renderOnce(device, *renderer, scene, floor, *target);
    const auto still = settle(device, *renderer, scene, floor, *target, 64);
    REQUIRE(first.size() == kSide * kSide && still.size() == first.size(), "floor captures");
    // Difference the error across one probe spacing in both directions. A shift in the mean disappears,
    // as does the real gradient toward the edge of the roof. Measure the remaining contrast relative to the light.
    const auto error = [&](int i) { return double(first[i].g) - double(still[i].g); };
    double start = 0, settled = 0, squares = 0;
    int count = 0;
    for (int y = 8; y < kSide - 8; ++y)
        for (int x = 8; x < kSide - 8; ++x, ++count) {
            const int i = y * kSide + x;
            start += first[i].g;
            settled += still[i].g;
            const double dx = error(i + 8) - error(i), dy = error(i + 8 * kSide) - error(i);
            squares += dx * dx + dy * dy;
        }
    REQUIRE(settled > 40 * count && settled < 180 * count, "floor in partial shade: %.2f", settled / count);
    const double noise = std::sqrt(squares / (2 * count)) / (settled / count);
    std::printf("  floor after turn %.2f, settled %.2f, local noise %.2f%%\n", start / count, settled / count,
                100 * noise);
    CHECK(std::abs(start - settled) < .15 * settled, "first light %.2f, settled %.2f", start / count, settled / count);
    CHECK(noise < .04, "spots on the newly visible floor: %.2f%%", 100 * noise);
}

// A glowing panel behind a leaf, darkness in front of it: the probes keep the direction of their light, so it comes
// through the leaf, and an opaque sheet beside it stays dark.
QUENCH_TEST(renderer_screen_probes_light_a_leaf_from_behind) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.indirectLight = IndirectLight::Gather;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (renderer->effects().indirectLight != IndirectLight::Gather) QUENCH_SKIP("requires ray tracing");
    const Result<SurfaceId> leaf = addLeaf(*renderer);
    REQUIRE(leaf, "%s", leaf.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    const MeshId sheet = addMesh(scene, planeMesh(glm::vec2(0.45f)));
    const glm::vec4 green(0.3f, 0.7f, 0.2f, 1.0f);
    const MaterialId thin =
        scene.addMaterial({.surface = *leaf, .baseColor = green, .roughness = 1, .doubleSided = true});
    const MaterialId solid = scene.addMaterial({.baseColor = green, .roughness = 1, .doubleSided = true});
    const auto standing = [](float x) {
        return glm::rotate(glm::translate(glm::mat4(1), {x, 0, 0}), glm::half_pi<float>(), {1, 0, 0});
    };
    scene.addInstance({.mesh = sheet, .material = thin, .transform = standing(-0.5f)});
    scene.addInstance({.mesh = sheet, .material = solid, .transform = standing(0.5f)});
    scene.addInstance({.mesh = addMesh(scene, boxMesh({2.5f, 2.5f, 0.05f})),
                       .material = scene.addMaterial({.baseColor = glm::vec4(0, 0, 0, 1), .emissive = glm::vec3(1.5f)}),
                       .transform = glm::translate(glm::mat4(1), {0, 0, -1.0f})});
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    View view = lookAt({0, 0, 2.4f}, {0, 0, 0});
    view.probeCenter = glm::vec3(0);
    const std::vector<Rgba8> pixels = settle(device, *renderer, scene, view, *target, 24);
    const Rgba8 through = at(pixels, pixelOf(view, {-0.5f, 0, 0})), dark = at(pixels, pixelOf(view, {0.5f, 0, 0}));
    std::printf("  leaf %d %d %d, opaque sheet %d %d %d\n", through.r, through.g, through.b, dark.r, dark.g, dark.b);
    CHECK(through.g > 70 && through.g > through.b + 20, "light comes through the leaf: %d %d %d", through.r, through.g,
          through.b);
    CHECK(through.g > dark.g + 50, "and not through the sheet: %d against %d", through.g, dark.g);
}

// The main pass that starts from the prepass's depth draws what it draws without: a cut-out in front of a box over a
// ground, once with the depth of the traced effects' prepass, once with a surface in view that has no G-buffer entry.
QUENCH_TEST(renderer_depth_reuse_keeps_the_picture) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.reflections = Reflections::RayTraced;
    std::array<std::vector<Rgba8>, 2> pictures;
    std::array<bool, 2> reused{};
    for (const int other : {0, 1}) {
        Result<Renderer> renderer = Renderer::create(device, settings);
        REQUIRE(renderer, "%s", renderer.error().c_str());
        if (renderer->effects().reflections != Reflections::RayTraced) QUENCH_SKIP("requires ray tracing");
        const Result<SurfaceId> leaf = addLeaf(*renderer);
        const Result<SurfaceId> plain =
            renderer->addSurface({.vertexShader = shaders::render_test.find("surface_vs"),
                                  .fragmentShader = shaders::render_test.find("surface_fs")});
        REQUIRE(leaf && plain, "surfaces");
        Scene scene(device);
        Environment e = sunOnly();
        e.skyAmbient = e.groundAmbient = glm::vec3(0.5f);
        scene.setEnvironment(e);
        addSun(scene, glm::normalize(glm::vec3(0.4f, -1.0f, -0.5f)));
        const std::vector<std::byte> holes = halfCutPixels();
        Result<TextureId> cut = scene.addTexture({.width = 16, .height = 16, .pixels = holes, .mipmaps = false});
        REQUIRE(cut, "%s", cut.error().c_str());
        const MeshId sheet = addMesh(scene, planeMesh(glm::vec2(0.8f)));
        const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.5f)));
        const auto standing = [](glm::vec3 p) {
            return glm::rotate(glm::translate(glm::mat4(1), p), glm::half_pi<float>(), {1, 0, 0});
        };
        scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(6.0f))),
                           .material = scene.addMaterial({.baseColor = {.5f, .4f, .3f, 1}, .roughness = .7f})});
        scene.addInstance({.mesh = box,
                           .material = scene.addMaterial({.baseColor = {.8f, .1f, .1f, 1}, .roughness = .8f}),
                           .transform = glm::translate(glm::mat4(1), {0, .5f, -1})});
        for (const float x : {-0.5f, 0.5f})
            scene.addInstance({.mesh = sheet,
                               .material = scene.addMaterial({.surface = x < 0 ? *leaf : SurfaceId{},
                                                              .baseColor = {.2f, .7f, .2f, 1},
                                                              .roughness = 1,
                                                              .alphaCutoff = .5f,
                                                              .doubleSided = true,
                                                              .textures = {*cut}}),
                               .transform = standing({x, .8f, 0})});
        // Far off in the upper corner.
        const MaterialId corner = scene.addMaterial({.surface = other ? *plain : SurfaceId{}});
        scene.addInstance({.mesh = box, .material = corner, .transform = glm::translate(glm::mat4(1), {-14, 9, -30})});
        Result<gpu::Texture> target = makeTarget(device);
        REQUIRE(target, "%s", target.error().c_str());
        const View view = lookAt({0, 1.2f, 3.2f}, {0, .6f, 0});
        pictures[std::size_t(other)] = settle(device, *renderer, scene, view, *target, 3);
        reused[std::size_t(other)] = renderer->stats().depthReused;
    }
    CHECK(reused[0] && !reused[1], "depth reused %d, with a surface without a G-buffer entry %d", int(reused[0]),
          int(reused[1]));
    int differing = 0, worst = 0;
    for (std::size_t i = kSize * kSize / 4; i < kSize * kSize; ++i) {
        const Rgba8 a = pictures[0][i], b = pictures[1][i];
        const int d = std::max({std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
        differing += d > 2;
        worst = std::max(worst, d);
    }
    std::printf("  %d pixels differ by more than 2 levels, at most %d\n", differing, worst);
    CHECK(differing == 0, "%d pixels differ, by up to %d levels", differing, worst);
}

// A clear layer over a matt material: the sky's image in it, dimmed paint under it, and with a coat of 0 nothing.
QUENCH_TEST(renderer_clear_coat) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const auto render = [&](MaterialDesc material, glm::vec3 sky, bool sun) {
        Scene scene(device);
        Environment e = sunOnly();
        e.skyZenith = e.skyHorizon = sky;
        e.skyAmbient = e.groundAmbient = glm::vec3(1.0f);
        scene.setEnvironment(e);
        if (sun) addSun(scene, glm::normalize(glm::vec3(0, -1.0f, 1.0f)));
        material.baseColor = {0.8f, 0.05f, 0.05f, 1};
        material.roughness = 1.0f;
        scene.addInstance(
            {.mesh = addMesh(scene, planeMesh(glm::vec2(30.0f))), .material = scene.addMaterial(material)});
        return renderOnce(device, *renderer, scene, lookAt({0, 1.0f, 3.0f}, {0, 0, 0}), *target);
    };
    const glm::vec3 blue(0.05f, 0.1f, 0.9f);
    const std::vector<Rgba8> matt = render({}, blue, false),
                             off = render({.clearCoat = 0, .clearCoatRoughness = .5f, .clearCoatReflectance = .3f},
                                          blue, false),
                             coat = render({.clearCoat = 1, .clearCoatRoughness = .03f}, blue, false),
                             night = render({.clearCoat = 1, .clearCoatRoughness = .03f}, glm::vec3(0), false),
                             flat = render({}, glm::vec3(0), false);
    CHECK(!std::memcmp(matt.data(), off.data(), kSize * kSize * sizeof(Rgba8)), "a coat of 0 changed the picture");
    // Grazing toward the horizon the layer mirrors most of the sky, near the feet little of it.
    const glm::ivec2 far{32, 20}, near{32, 60};
    const Rgba8 a = at(coat, far), b = at(coat, near), m = at(matt, far), n = at(matt, near);
    std::printf("  coat far %d %d %d near %d %d %d, matt far %d %d %d near %d %d %d\n", a.r, a.g, a.b, b.r, b.g, b.b,
                m.r, m.g, m.b, n.r, n.g, n.b);
    CHECK(a.b > m.b + 40 && a.b - m.b > 2 * (b.b - n.b), "the sky in the layer at a grazing angle: %d against %d", a.b,
          m.b);
    CHECK(at(night, far).r + 8 < at(flat, far).r, "the paint under it is dimmed: %d against %d", at(night, far).r,
          at(flat, far).r);
    // The sun's image: a sharp highlight where the matt surface has none.
    const std::vector<Rgba8> shiny = render({.clearCoat = 1, .clearCoatRoughness = .1f}, glm::vec3(0), true),
                             dull = render({}, glm::vec3(0), true);
    int peak = 0, flatPeak = 0;
    for (std::size_t i = 0; i < shiny.size(); ++i) {
        peak = std::max(peak, int(shiny[i].b));
        flatPeak = std::max(flatPeak, int(dull[i].b));
    }
    CHECK(peak > flatPeak + 60, "the sun's highlight in the layer: %d against %d", peak, flatPeak);
}

// The tint absorbs light where the sheet is clear. Only the screen print returns diffuse light.
QUENCH_TEST(renderer_coated_pane_print) {
    QUENCH_GPU_DEVICE(device);
    auto renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    auto target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const auto sample = [&](float alpha, float clear) {
        Scene scene(device);
        scene.setEnvironment(sunOnly());
        addSun(scene, kSunDown);
        scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(4))),
                           .material = scene.addMaterial({.baseColor = {.2f, .4f, .7f, alpha},
                                                          .blend = BlendMode::AlphaBlend,
                                                          .clearCoat = 1.f,
                                                          .clearCoatRoughness = .03f,
                                                          .paneOpacity = clear})});
        const auto view = lookAt({0, 2, 0}, {0, 0, 0}, {0, 0, -1});
        const auto frame = renderOnce(device, *renderer, scene, view, *target);
        return sum(at(frame, {32, 32}));
    };
    const int glass = sample(.4f, .4f), ordinary = sample(.4f, 0), edge = sample(.7f, .4f);
    const int ink = sample(1, .4f), paint = sample(1, 0);
    CHECK(glass + 40 < ordinary && glass < edge && edge < ink, "clear %d, ordinary %d, edge %d, ink %d", glass,
          ordinary, edge, ink);
    CHECK(std::abs(ink - paint) <= 3, "opaque ink %d vs paint %d", ink, paint);
}

// A clear pane with a coat mirrors what the camera cannot see, with traced reflections. Without the coat it does not.
QUENCH_TEST(renderer_pane_mirrors_the_scene) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.reflections = Reflections::RayTraced;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    if (!lightingActive(device, *renderer, "ray-traced reflections: ")) QUENCH_SKIP("no ray tracing");
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt({0, 0, 3.0f}, {0, 0, 0});
    const auto render = [&](float coat, bool wall) {
        Scene scene(device);
        scene.setEnvironment(sunOnly());
        const MeshId box = addMesh(scene, boxMesh(glm::vec3(1.0f)));
        scene.addInstance({.mesh = addMesh(scene, boxMesh({1.5f, 1.5f, 0.01f})),
                           .material = scene.addMaterial({.baseColor = {0, 0, 0, .02f},
                                                          .roughness = 1,
                                                          .blend = BlendMode::AlphaBlend,
                                                          .clearCoat = coat,
                                                          .clearCoatRoughness = .02f,
                                                          .clearCoatReflectance = .5f})});
        scene.addInstance({.mesh = box, // behind the eye
                           .material = scene.addMaterial({.baseColor = {0, 0, 0, 1}, .emissive = {4, 0, 0}}),
                           .transform = glm::translate(glm::mat4(1), {0, 0, 5.0f})});
        if (wall)
            scene.addInstance({.mesh = box,
                               .material = scene.addMaterial({.baseColor = {0, 0, 0, 1}, .emissive = {0, .3f, 0}}),
                               .transform = glm::scale(glm::translate(glm::mat4(1), {0, 0, 1}), glm::vec3(.3f))});
        return settle(device, *renderer, scene, view, *target, 3);
    };
    const Rgba8 with = at(render(1, false), {32, 32}), without = at(render(0, false), {32, 32}),
                hidden = at(render(1, true), {32, 32});
    std::printf("  pane %d %d %d, without a coat %d %d %d, behind a box %d %d %d\n", with.r, with.g, with.b, without.r,
                without.g, without.b, hidden.r, hidden.g, hidden.b);
    CHECK(with.r > 120, "the box behind the eye in the pane: %d", with.r);
    CHECK(without.r < with.r / 2 && without.b > without.r, "only the sky behind the pane without the coat: %d %d %d",
          without.r, without.g, without.b);
    CHECK(hidden.r < 20 && hidden.g > 40, "a box in front of the pane hides it: %d %d", hidden.r, hidden.g);
}

// A blended surface with a softness fades in front of the wall it cuts through (MaterialDesc::softness), where one
// without it ends at a hard line. Clear of the wall, and with nothing behind it, it is as it was.
QUENCH_TEST(renderer_soft_edges) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const View view = lookAt({0, 0, 6.0f}, {0, 0, 0});
    // A veil turned by 45 degrees through a wall at z = 0: at x it stands x in front of the wall.
    const glm::mat4 turned = glm::rotate(glm::rotate(glm::mat4(1), glm::radians(-45.0f), glm::vec3(0, 1, 0)),
                                         glm::radians(90.0f), glm::vec3(1, 0, 0));
    const auto render = [&](float softness, bool wall) {
        Scene scene(device);
        scene.setEnvironment(sunOnly());
        scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(5.0f))),
                           .material = scene.addMaterial({.baseColor = {0, 0, 0, 1},
                                                          .emissive = {0, .5f, 0},
                                                          .blend = BlendMode::AlphaBlend,
                                                          .softness = softness}),
                           .transform = turned});
        if (wall)
            scene.addInstance({.mesh = addMesh(scene, boxMesh({8.0f, 8.0f, .05f})),
                               .material = scene.addMaterial({.baseColor = {0, 0, 0, 1}}),
                               .transform = glm::translate(glm::mat4(1), {0, 0, -.05f})});
        return renderOnce(device, *renderer, scene, view, *target);
    };
    const std::vector<Rgba8> hard = render(0, true), soft = render(1, true), open = render(0, false),
                             openSoft = render(1, false);
    const auto share = [&](float x) {
        const glm::ivec2 p = pixelOf(view, {x, 0, x});
        return sceneValue(at(soft, p)).g / std::max(sceneValue(at(hard, p)).g, 1e-3f);
    };
    const int behind = at(soft, pixelOf(view, {-1, 0, 0})).g, line = at(hard, pixelOf(view, {.15f, 0, .15f})).g;
    std::printf("  behind the wall %d, hard at the wall %d; soft by hard at 0.15 m %.2f, 0.5 m %.2f, 1.4 m %.2f\n",
                behind, line, double(share(.15f)), double(share(.5f)), double(share(1.4f)));
    CHECK(behind < 10 && line > 100, "the wall hides one half (%d), a hard edge is as bright as the rest (%d)", behind,
          line);
    CHECK(share(.15f) < .2f, "it fades out towards the wall: %.2f", double(share(.15f)));
    CHECK(std::abs(share(.5f) - .5f) < .15f, "half of it at half the distance: %.2f", double(share(.5f)));
    CHECK(share(1.4f) > .97f, "all of it clear of the wall: %.2f", double(share(1.4f)));
    int apart = 0;
    for (std::size_t i = 0; i < open.size(); ++i) apart = std::max(apart, std::abs(open[i].g - openSoft[i].g));
    CHECK(apart <= 1, "with nothing behind it a soft veil is a hard one: %d levels apart", apart);
}

// The eye opens in the dark: a picture that is dark as a whole is lifted, a bright one stays, and 0 is off.
QUENCH_TEST(renderer_eye_adaptation) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    const auto render = [&](float glow, float strength, int frames) {
        RenderSettings settings = plainSettings();
        settings.eyeAdaptation = strength;
        renderer->setSettings(settings);
        Scene scene(device);
        scene.setEnvironment(sunOnly());
        scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(50.0f))),
                           .material = scene.addMaterial({.baseColor = {0, 0, 0, 1}, .emissive = glm::vec3(glow)})});
        View view = lookAt({0, 2, 0}, {0, 0, 0}, {0, 0, -1});
        std::vector<Rgba8> pixels;
        for (int i = 0; i < frames; ++i) {
            view.time = 10.0 + i / 10.0;
            pixels = renderOnce(device, *renderer, scene, view, *target);
        }
        return meanGreen(pixels);
    };
    const float dark = render(0.05f, 0, 1), lifted = render(0.05f, 1, 60), bright = render(0.5f, 0, 1),
                kept = render(0.5f, 1, 60), half = render(0.05f, .5f, 60);
    std::printf("  dark %.1f, lifted %.1f, half %.1f; bright %.1f, kept %.1f\n", double(dark), double(lifted),
                double(half), double(bright), double(kept));
    CHECK(lifted > dark + 15 && half > dark + 5 && half < lifted, "a dark picture is lifted: %.1f to %.1f and %.1f",
          double(dark), double(half), double(lifted));
    CHECK(std::abs(kept - bright) < 1.0f, "a bright one is not: %.1f against %.1f", double(kept), double(bright));
}

// Exactly half the image is a dark foreground and half a bright opening. Changing the meter must change the
// exposure of both, without changing either light. A cut resets the eye even if only the metering has changed.
QUENCH_TEST(renderer_eye_backlight) {
    QUENCH_GPU_DEVICE(device);
    auto settings = plainSettings();
    settings.eyeAdaptation = 1.0f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    scene.setEnvironment(sunOnly());
    auto panel = [&](float glow, glm::vec3 centre) {
        scene.addInstance({.mesh = addMesh(scene, planeMesh(glm::vec2(4.0f))),
                           .material = scene.addMaterial({.baseColor = {0, 0, 0, 1}, .emissive = glm::vec3(glow)}),
                           .transform = glm::translate(glm::mat4(1), centre)});
    };
    panel(.035f, {0, 0, 0});
    panel(.84f, {4, .1f, 0});
    View view = lookAt({0, 2, 0}, {0, 0, 0}, {0, 0, -1});
    const auto frame = [&](float weight, bool cut = true) {
        settings.eyeHighlightWeight = weight;
        renderer->setSettings(settings);
        view.time += .2;
        view.cut = cut;
        const auto image = renderOnce(device, *renderer, scene, view, *target);
        return glm::ivec2(at(image, {16, 32}).g, at(image, {48, 32}).g);
    };
    const float original = settings.eyeHighlightWeight;
    const auto full = frame(original), opening = frame(0, false), dark = frame(0);
    const auto closing = frame(1, false), half = frame(.5f);
    std::printf("  room / window: full %d / %d, half %d / %d, no excess %d / %d, opening %d, closing %d\n", full.x,
                full.y, half.x, half.y, dark.x, dark.y, opening.x, closing.x);
    CHECK(original == 1 && full.x < half.x && half.x < dark.x && dark.x > full.x + 10, "room follows the meter");
    CHECK(full.y > full.x && dark.y > full.y + 5, "the opening also gets brighter");
    CHECK(opening.x > full.x && opening.x < dark.x && closing.x > full.x && closing.x < dark.x,
          "the eye takes time in either direction");
    CHECK(frame(2) == full && frame(-1) == dark, "highlight weight is bounded");
    settings.eyeAdaptation = 0;
    CHECK(frame(0) == full, "off bypasses the meter");
    // A quarter of grey over half the field with all positive stops ignored asks for one stop.
    // The same brightness must result from doubling the material with the meter off.
    Scene reference(device);
    reference.setEnvironment(sunOnly());
    reference.addInstance(
        {.mesh = addMesh(reference, planeMesh(glm::vec2(4.0f))),
         .material = reference.addMaterial({.baseColor = {0, 0, 0, 1}, .emissive = glm::vec3(.07f)})});
    const auto expected = renderOnce(device, *renderer, reference, view, *target);
    CHECK(std::abs(dark.x - at(expected, {16, 32}).g) <= 2, "one stop");
}

// The sun in the picture dazzles, and what covers it takes the glare away.
QUENCH_TEST(renderer_sun_glare) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.bloom = true;
    settings.sunGlare = 1.0f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    Environment e = sunOnly();
    e.skyZenith = e.skyHorizon = glm::vec3(0.1f);
    e.sunDisc = glm::vec3(400.0f);
    scene.setEnvironment(e);
    addSun(scene, {0, 0, 1}); // the sun straight ahead of an eye that looks along -z
    const InstanceId shade =
        scene.addInstance({.mesh = addMesh(scene, boxMesh({.2f, .2f, .05f})),
                           .material = scene.addMaterial({.baseColor = {0, 0, 0, 1}, .roughness = 1}),
                           .transform = glm::translate(glm::mat4(1), {0, 9, -2})});
    View view = lookAt({0, 0, 0}, {0, 0, -1});
    const auto frames = [&] {
        std::vector<Rgba8> pixels;
        for (int i = 0; i < 12; ++i) {
            view.time += 0.1;
            pixels = renderOnce(device, *renderer, scene, view, *target);
        }
        return meanGreen(pixels);
    };
    const float dazzled = frames();
    CHECK(renderer->stats().sunGlare, "no glare with the sun in the picture");
    scene.setTransform(shade, glm::translate(glm::mat4(1), {0, 0, -2}), true);
    const float covered = frames();
    settings.sunGlare = 0.0f;
    renderer->setSettings(settings);
    const float coveredOff = frames();
    CHECK(!renderer->stats().sunGlare, "glare while off");
    scene.setTransform(shade, glm::translate(glm::mat4(1), {0, 9, -2}), true);
    const float off = frames();
    std::printf("  mean green: glare %.1f, off %.1f; covered %.1f, off %.1f\n", double(dazzled), double(off),
                double(covered), double(coveredOff));
    CHECK(dazzled > off + 2.0f, "the glare lights the picture: %.1f against %.1f", double(dazzled), double(off));
    CHECK(std::abs(covered - coveredOff) < 1.0f, "a covered sun has none: %.1f against %.1f", double(covered),
          double(coveredOff));
}

// A sun half set behind a dark sea: its glare thins away over the water. It used to draw the hidden half of the disc.
QUENCH_TEST(renderer_sun_glare_draws_no_second_disc) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.bloom = true;
    settings.bloomThreshold = 1e6f; // the glare alone
    settings.sunGlare = 0.004f;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    Environment e = sunOnly();
    e.sunDisc = glm::vec3(400.0f);
    e.sunAngularRadius = 0.0105f; // 0.6 degrees, as games draw a low sun
    scene.setEnvironment(e);
    addSun(scene, {0, 0, 1});
    scene.addInstance({.mesh = addMesh(scene, boxMesh({4, 4, .05f})),
                       .material = scene.addMaterial({.baseColor = {0, 0, 0, 1}, .roughness = 1}),
                       .transform = glm::translate(glm::mat4(1), {0, -4, -2})});
    View view = lookAt({0, 0, 0}, {0, 0, -1});
    view.fovY = 0.06f; // 18.6 pixels to a degree
    std::vector<Rgba8> pixels;
    for (int i = 0; i < 12; ++i) {
        view.time += 0.1;
        pixels = renderOnce(device, *renderer, scene, view, *target);
    }
    CHECK(renderer->stats().sunGlare, "no glare of a sun half set");
    const auto below = [&](std::size_t rows) { return sceneValue(pixels[(kSize / 2 + rows) * kSize + kSize / 2]).g; };
    const float edge = below(1), deep = below(7), far = below(14);
    std::printf("  glare over the sea: %.3f at its edge, %.3f 0.4 degrees below, %.3f 0.8 below\n", double(edge),
                double(deep), double(far));
    CHECK(edge > 0.5f, "no glare over the edge of the sea: %.3f", double(edge));
    CHECK(deep < 0.6f * edge && far < 0.5f * deep, "the hidden half of the sun shows: %.3f, %.3f, %.3f", double(edge),
          double(deep), double(far));
}

// Every surface's haze reads the sky from a ring of bearings worked out on the CPU: it has to be the sky that the GPU
// draws. And the light around a sun that has set: warm over it, the gradient's blue on the far side.
QUENCH_TEST(renderer_air_around_the_horizon) {
    QUENCH_GPU_DEVICE(device);
    Result<Renderer> renderer = Renderer::create(device, plainSettings());
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    // The middle of a picture just above the horizon at a bearing from the sun: the sky, or a wall in a dense fog.
    const auto look = [&](Environment e, float sunDegrees, float bearing, bool wall) {
        Scene scene(device);
        if (!wall) e.fogDensity = 0.0f; // a fog lies over the sky as well
        scene.setEnvironment(e);
        const float height = glm::radians(sunDegrees), a = glm::radians(bearing);
        addSun(scene, {0, -std::sin(height), std::cos(height)});
        const glm::vec3 d(std::sin(a), 0.06f, -std::cos(a));
        if (wall)
            scene.addInstance({.mesh = addMesh(scene, boxMesh(glm::vec3(1.0f))),
                               .material = scene.addMaterial({}),
                               .transform = glm::translate(glm::mat4(1), d * 6.0f)});
        const std::vector<Rgba8> p = renderOnce(device, *renderer, scene, lookAt(glm::vec3(0), d), *target);
        return (sceneValue(at(p, {31, 31})) + sceneValue(at(p, {32, 31})) + sceneValue(at(p, {31, 32})) +
                sceneValue(at(p, {32, 32}))) *
               0.25f;
    };
    // A black fog under the scattering sky takes 0.6 * 0.5 of the sky behind it.
    Environment day = sunOnly();
    day.skyZenith = {0.05f, 0.10f, 0.20f};
    day.skyHorizon = {0.10f, 0.12f, 0.14f};
    day.atmosphere = 1.0f;
    day.fogColor = glm::vec3(0.0f);
    day.fogDensity = 10.0f;
    day.fogMaxAmount = 1.0f;
    float worst = 0.0f;
    for (const float sun : {6.0f, 35.0f})
        for (const float bearing : {14.0f, 32.0f, 50.0f, 110.0f, 180.0f}) {
            const glm::vec3 sky = look(day, sun, bearing, false) * 0.3f, air = look(day, sun, bearing, true);
            std::printf("  sun %2.0f, bearing %3.0f: sky %.3f %.3f %.3f, air %.3f %.3f %.3f\n", double(sun),
                        double(bearing), double(sky.r), double(sky.g), double(sky.b), double(air.r), double(air.g),
                        double(air.b));
            for (int i = 0; i < 3; ++i) worst = std::max(worst, std::abs(air[i] / sky[i] - 1.0f));
        }
    CHECK(worst < 0.05f, "the ring is not the sky: %.3f off", double(worst));

    Environment dusk = sunOnly();
    dusk.skyZenith = {0.02f, 0.05f, 0.14f};
    dusk.skyHorizon = {0.10f, 0.14f, 0.24f};
    dusk.fogColor = glm::vec3(0.0f);
    dusk.fogDensity = 10.0f;
    dusk.fogMaxAmount = 1.0f;
    const glm::vec3 without = look(dusk, -2, 0, false);
    CHECK(without.b > without.r, "the bare gradient is blue");
    CHECK(glm::length(look(dusk, -2, 0, true)) < 0.01f, "a black fog without a twilight");
    dusk.twilight = {1.0f, 0.8f, 0.7f};
    const glm::vec3 over = look(dusk, -2, 0, false), side = look(dusk, -2, 90, false), far = look(dusk, -2, 180, false),
                    air = look(dusk, -2, 0, true), farAir = look(dusk, -2, 180, true);
    std::printf("  twilight over the sun %.3f %.3f %.3f, aside %.3f %.3f %.3f, far %.3f %.3f %.3f\n", double(over.r),
                double(over.g), double(over.b), double(side.r), double(side.g), double(side.b), double(far.r),
                double(far.g), double(far.b));
    CHECK(over.r > 2.5f * over.b && over.r > 4.0f * without.r, "warm over the sun: %.3f %.3f %.3f", double(over.r),
          double(over.g), double(over.b));
    CHECK(side.r < over.r * 0.5f && far.b > far.r, "blue on the far side: %.3f %.3f %.3f", double(far.r), double(far.g),
          double(far.b));
    CHECK(air.r > 0.2f && air.r > 2.0f * air.b && farAir.r < 0.01f, "the fog glows on the sun's side alone: %.3f, %.3f",
          double(air.r), double(farAir.r));
}

// Two walls side by side hide what neither hides alone, a gap between them shows it, and what a vertex shader moves is
// left out only when RenderSettings::occlusionPadding says how far.
QUENCH_TEST(renderer_walls_hide_together) {
    QUENCH_GPU_DEVICE(device);
    RenderSettings settings = plainSettings();
    settings.occlusionCulling = true;
    Result<Renderer> renderer = Renderer::create(device, settings);
    REQUIRE(renderer, "%s", renderer.error().c_str());
    Result<gpu::Texture> target = makeTarget(device);
    REQUIRE(target, "%s", target.error().c_str());
    Scene scene(device);
    const MeshId box = addMesh(scene, boxMesh(glm::vec3(0.3f)));
    const MaterialId material = scene.addMaterial({});
    scene.addInstance({.mesh = box, .material = material, .transform = glm::translate(glm::mat4(1), {0, 0, -2})});
    const View view = lookAt({0, 0, 5}, {0, 0, 0});
    const auto walls = [&](float gap) {
        const float half = 1.5f;
        const Occluder panels[] = {{{-half - gap / 2, 0, 0}, {half, 0, 0}, {0, 1.5f, 0}},
                                   {{half + gap / 2, 0, 0}, {half, 0, 0}, {0, 1.5f, 0}}};
        scene.setOccluders(panels);
        renderOnce(device, *renderer, scene, view, *target);
        return renderer->stats().occluded;
    };
    CHECK(walls(0.0f) == 1, "both walls hide the box together: %u", renderer->stats().occluded);
    CHECK(walls(0.2f) == 0, "it shows through the gap: %u", renderer->stats().occluded);
    const Result<SurfaceId> sway =
        renderer->addSurface({.vertexShader = shaders::render_sway.find("surface_vs"),
                              .fragmentShader = shaders::render_sway.find("surface_fs"),
                              .shadowVertexShader = shaders::render_sway.find("surface_shadow_vs")});
    REQUIRE(sway, "%s", sway.error().c_str());
    scene.setMaterial(material, {.surface = *sway});
    CHECK(walls(0.0f) == 0, "a moving surface without a padding is drawn: %u", renderer->stats().occluded);
    settings.occlusionPadding = 0.2f;
    renderer->setSettings(settings);
    CHECK(walls(0.0f) == 1, "with a padding it is hidden: %u", renderer->stats().occluded);
    settings.occlusionPadding = 3.0f;
    renderer->setSettings(settings);
    CHECK(walls(0.0f) == 0, "a padding that reaches past the walls: %u", renderer->stats().occluded);
}
