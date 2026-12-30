// The render module's CPU parts: handles, effect fallbacks, cascades, projection, jitter, procedural meshes and the
// daylight palette. No GPU device.

#include "Test.h"
#include "render/Effects.h"
#include "render/RayTracing.h"
#include "render/SlotMap.h"

#include <quench/render/Cascades.h>
#include <quench/render/Daylight.h>
#include <quench/render/MeshBuilder.h>
#include <quench/render/Projection.h>
#include <quench/render/ToneMap.h>

#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

using namespace quench;
using namespace quench::render;

QUENCH_TEST(slot_map_detects_stale_handles) {
    quench::render::detail::SlotMap<MeshId, int> map;
    const MeshId a = map.add(1);
    const MeshId b = map.add(2);
    CHECK(map.size() == 2, "size %u", map.size());
    CHECK(map.get(a) && *map.get(a) == 1, "a");
    CHECK(map.remove(a), "remove a");
    CHECK(!map.get(a), "a is stale after removal");
    CHECK(!map.remove(a), "a removed twice");
    const MeshId c = map.add(3);
    CHECK(c.index == a.index && c.generation != a.generation, "slot reused with a new generation (%u, %u)", c.index,
          c.generation);
    CHECK(!map.get(a) && map.get(c) && *map.get(c) == 3, "the old handle does not reach the new value");
    CHECK(map.get(b) && *map.get(b) == 2, "b unchanged");
    CHECK(!map.get(MeshId{}), "null handle");
    CHECK(!MeshId{} && bool(c), "null converts to false");
}

QUENCH_TEST(effects_fall_back_by_device_support) {
    RenderSettings s;
    s.shadowCascades = 3;
    s.antiAliasing = AntiAliasing::Taa;
    quench::render::detail::DeviceSupport full{.shadowArray = true,
                                               .depthClamp = true,
                                               .sampledDepth = true,
                                               .velocityTarget = true,
                                               .transmittanceArray = true};
    ActiveEffects e = quench::render::detail::selectEffects(s, full);
    CHECK(e.shadowCascades == 3 && e.shadowDepthClamp && e.antiAliasing == AntiAliasing::Taa && e.bloom &&
              e.translucentShadows == TranslucentShadows::Map,
          "full");

    quench::render::detail::DeviceSupport noTransmittance = full;
    noTransmittance.transmittanceArray = false;
    CHECK(quench::render::detail::selectEffects(s, noTransmittance).translucentShadows == TranslucentShadows::Dithered,
          "translucent shadows are dithered without an Rgba16Float texture array target");
    s.translucentShadows = TranslucentShadows::Dithered;
    CHECK(quench::render::detail::selectEffects(s, full).translucentShadows == TranslucentShadows::Dithered,
          "dithered when asked");
    s.translucentShadows = TranslucentShadows::Map;

    quench::render::detail::DeviceSupport noDepthSampling = full;
    noDepthSampling.sampledDepth = false;
    e = quench::render::detail::selectEffects(s, noDepthSampling);
    CHECK(e.antiAliasing == AntiAliasing::Fxaa, "TAA falls back to FXAA without a sampled depth buffer");

    quench::render::detail::DeviceSupport noVelocity = full;
    noVelocity.velocityTarget = false;
    CHECK(quench::render::detail::selectEffects(s, noVelocity).antiAliasing == AntiAliasing::Fxaa,
          "TAA needs Rg16Float");

    quench::render::detail::DeviceSupport noArray = full;
    noArray.shadowArray = false;
    e = quench::render::detail::selectEffects(s, noArray);
    CHECK(e.shadowCascades == 0 && !e.shadowDepthClamp, "no shadows without a depth texture array");

    quench::render::detail::DeviceSupport noClamp = full;
    noClamp.depthClamp = false; // the iOS Simulator
    e = quench::render::detail::selectEffects(s, noClamp);
    CHECK(e.shadowCascades == 3 && !e.shadowDepthClamp, "shadows without depth clamp");

    s.shadowCascades = 9;
    CHECK(quench::render::detail::selectEffects(s, full).shadowCascades == kMaxCascades, "cascades clamped to %d",
          kMaxCascades);
    s.bloom = false;
    s.antiAliasing = AntiAliasing::None;
    e = quench::render::detail::selectEffects(s, full);
    CHECK(!e.bloom && e.antiAliasing == AntiAliasing::None, "off stays off");
}

QUENCH_TEST(effects_ray_tracing_and_upscaling_fall_back) {
    using quench::render::detail::selectEffects;
    RenderSettings s;
    s.shadowCascades = 3;
    s.sunShadows = SunShadows::RayTraced;
    s.ambientOcclusion = AmbientOcclusion::RayTraced;
    s.antiAliasing = AntiAliasing::Fxaa;
    s.upscaling = Upscaling::Temporal;
    s.renderScale = 0.5f;
    const quench::render::detail::DeviceSupport maps{.shadowArray = true,
                                                     .depthClamp = true,
                                                     .sampledDepth = true,
                                                     .velocityTarget = true,
                                                     .transmittanceArray = true};
    quench::render::detail::DeviceSupport full = maps;
    full.rayTracing = full.spatialUpscaling = full.temporalUpscaling = true;

    ActiveEffects e = selectEffects(s, full);
    CHECK(e.sunShadows == SunShadows::RayTraced && e.shadowCascades == 0 &&
              e.ambientOcclusion == AmbientOcclusion::RayTraced,
          "ray-traced shadows replace the cascades");
    CHECK(e.upscaling == Upscaling::Temporal && e.antiAliasing == AntiAliasing::Taa,
          "temporal upscaling takes TAA's jitter and motion");
    e = selectEffects(s, maps);
    CHECK(e.sunShadows == SunShadows::ShadowMaps && e.shadowCascades == 3 &&
              e.ambientOcclusion == AmbientOcclusion::None,
          "without ray tracing: the cascades, no ambient occlusion");
    CHECK(e.upscaling == Upscaling::Bilinear && e.antiAliasing == AntiAliasing::Fxaa,
          "without MetalFX: bilinear, the antialiasing asked for");

    quench::render::detail::DeviceSupport noVelocity = full;
    noVelocity.velocityTarget = false;
    CHECK(selectEffects(s, noVelocity).upscaling == Upscaling::Bilinear, "temporal upscaling needs motion vectors");
    s.upscaling = Upscaling::Spatial;
    CHECK(selectEffects(s, full).upscaling == Upscaling::Spatial, "spatial below full size");
    s.renderScale = 1.0f;
    CHECK(selectEffects(s, full).upscaling == Upscaling::Bilinear, "nothing to upscale at full size");
    s.shadowCascades = 0;
    e = selectEffects(s, full);
    CHECK(e.sunShadows == SunShadows::ShadowMaps && e.shadowCascades == 0, "shadowCascades 0: no sun shadows");
}

QUENCH_TEST(effects_screen_space_fallbacks) {
    using quench::render::detail::selectEffects;
    RenderSettings s;
    s.ambientOcclusion = AmbientOcclusion::RayTraced;
    const quench::render::detail::DeviceSupport maps{.shadowArray = true,
                                                     .depthClamp = true,
                                                     .sampledDepth = true,
                                                     .velocityTarget = true,
                                                     .transmittanceArray = true,
                                                     .screenSpace = true};
    quench::render::detail::DeviceSupport full = maps;
    full.rayTracing = full.rayLighting = true;
    CHECK(selectEffects(s, maps).ambientOcclusion == AmbientOcclusion::None,
          "without ray tracing and without the fallbacks: no occlusion");
    s.screenSpaceFallbacks = true;
    CHECK(selectEffects(s, maps).ambientOcclusion == AmbientOcclusion::ScreenSpace,
          "with the fallbacks: screen-space occlusion");
    CHECK(selectEffects(s, full).ambientOcclusion == AmbientOcclusion::RayTraced, "traced where the device can");
    s.ambientOcclusion = AmbientOcclusion::ScreenSpace;
    s.screenSpaceFallbacks = false;
    CHECK(selectEffects(s, full).ambientOcclusion == AmbientOcclusion::ScreenSpace,
          "asked for: screen-space occlusion also where rays could run");
    quench::render::detail::DeviceSupport noDepth = maps;
    noDepth.sampledDepth = false;
    CHECK(selectEffects(s, noDepth).ambientOcclusion == AmbientOcclusion::None, "it needs a depth buffer to sample");
    quench::render::detail::DeviceSupport noPipelines = maps;
    noPipelines.screenSpace = false;
    CHECK(selectEffects(s, noPipelines).ambientOcclusion == AmbientOcclusion::None, "and its pipelines");
    s.upscaling = Upscaling::TemporalDenoised;
    full.temporalUpscaling = full.denoisedUpscaling = true;
    CHECK(selectEffects(s, full).upscaling == Upscaling::Temporal,
          "nothing traced for the denoising upscaler: temporal upscaling");

    RenderSettings diffuse;
    diffuse.indirectLight = IndirectLight::Hybrid;
    CHECK(selectEffects(diffuse, full).indirectLight == IndirectLight::Hybrid, "hybrid with both techniques");
    CHECK(selectEffects(diffuse, maps).indirectLight == IndirectLight::ScreenSpace, "hybrid without ray queries");
    CHECK(selectEffects(diffuse, noDepth).indirectLight == IndirectLight::Sky, "hybrid without either technique");
    diffuse.indirectLight = IndirectLight::Gather;
    CHECK(selectEffects(diffuse, full).indirectLight == IndirectLight::Gather, "screen probes where rays can run");
    CHECK(selectEffects(diffuse, maps).indirectLight == IndirectLight::ScreenSpace,
          "screen probes without ray queries");
    CHECK(selectEffects(diffuse, noDepth).indirectLight == IndirectLight::Sky, "screen probes without a depth to read");
    diffuse.indirectLight = IndirectLight::Hybrid;
    auto gridOnly = full;
    gridOnly.screenBounce = false;
    CHECK(selectEffects(diffuse, gridOnly).indirectLight == IndirectLight::Probes, "independent grid fallback");
    diffuse.indirectLight = IndirectLight::ScreenSpace;
    diffuse.upscaling = Upscaling::TemporalDenoised;
    CHECK(selectEffects(diffuse, full).indirectLight == IndirectLight::ScreenSpace &&
              selectEffects(diffuse, full).upscaling == Upscaling::Temporal,
          "a screen gather never requests ray denoising inputs");
    CHECK(selectEffects(diffuse, gridOnly).indirectLight == IndirectLight::Sky,
          "a screen gather must not switch on the more expensive grid");

    // Reflections: ray traced, else screen space with the fallbacks, else the sky's.
    RenderSettings r;
    r.reflections = Reflections::RayTraced;
    CHECK(selectEffects(r, maps).reflections == Reflections::Sky, "without the fallbacks: the sky's reflections");
    r.screenSpaceFallbacks = true;
    CHECK(selectEffects(r, maps).reflections == Reflections::ScreenSpace, "with the fallbacks: screen-space ones");
    CHECK(selectEffects(r, full).reflections == Reflections::RayTraced, "traced where the device can");
    quench::render::detail::DeviceSupport noLighting = full;
    noLighting.rayLighting = false;
    CHECK(selectEffects(r, noLighting).reflections == Reflections::ScreenSpace,
          "no traced lighting shaders: screen-space ones");
    r.reflections = Reflections::ScreenSpace;
    r.screenSpaceFallbacks = false;
    CHECK(selectEffects(r, full).reflections == Reflections::ScreenSpace,
          "asked for: screen-space reflections also where rays could run");
    CHECK(selectEffects(r, noDepth).reflections == Reflections::Sky &&
              selectEffects(r, noPipelines).reflections == Reflections::Sky,
          "they need a depth buffer to sample and their pipelines");
    r.upscaling = Upscaling::TemporalDenoised;
    CHECK(selectEffects(r, full).upscaling == Upscaling::Temporal,
          "screen-space reflections are not traced: temporal upscaling");
}

QUENCH_TEST(effects_ray_traced_lighting_falls_back) {
    using quench::render::detail::selectEffects;
    RenderSettings s;
    s.localLightShadows = 9;
    s.reflections = Reflections::RayTraced;
    s.indirectLight = IndirectLight::RayTraced;
    s.rayDenoiser = RayDenoiser::Temporal;
    s.upscaling = Upscaling::TemporalDenoised;
    s.renderScale = 0.5f;
    quench::render::detail::DeviceSupport full{.shadowArray = true,
                                               .depthClamp = true,
                                               .sampledDepth = true,
                                               .velocityTarget = true,
                                               .transmittanceArray = true,
                                               .rayTracing = true,
                                               .rayLighting = true,
                                               .spatialUpscaling = true,
                                               .temporalUpscaling = true,
                                               .denoisedUpscaling = true};
    ActiveEffects e = selectEffects(s, full);
    CHECK(e.localLightShadows == kMaxRayLocalShadows && e.reflections == Reflections::RayTraced &&
              e.indirectLight == IndirectLight::RayTraced && e.rayDenoiser == RayDenoiser::Temporal,
          "everything traced, local light shadows clamped to %d: %d", kMaxRayLocalShadows, e.localLightShadows);
    CHECK(e.upscaling == Upscaling::TemporalDenoised && e.antiAliasing == AntiAliasing::Taa,
          "the denoising upscaler takes TAA's jitter and motion");

    auto maps = s;
    maps.localShadowMapsOnly = true;
    maps.localShadowMapSize = 512;
    const auto raster = selectEffects(maps, full);
    CHECK(raster.localShadowMaps == kMaxRayLocalShadows && raster.localLightShadows == 0 &&
              raster.reflections == Reflections::RayTraced,
          "raster lamp shadows can coexist with traced reflections");
    maps.localShadowMapSize = 0;
    CHECK(selectEffects(maps, full).localLightShadows == 0 && selectEffects(maps, full).localShadowMaps == 0,
          "maps only with no size does not start ray tracing");
    quench::render::detail::DeviceSupport noDenoiser = full;
    noDenoiser.denoisedUpscaling = false;
    CHECK(selectEffects(s, noDenoiser).upscaling == Upscaling::Temporal,
          "without the denoising upscaler: temporal upscaling (and the engine's denoiser)");
    quench::render::detail::DeviceSupport noLighting = full;
    noLighting.rayLighting = false;
    e = selectEffects(s, noLighting);
    CHECK(e.reflections == Reflections::Sky && e.indirectLight == IndirectLight::Sky && e.localLightShadows > 0,
          "without the lighting shaders: the sky's light, traced shadows stay");
    quench::render::detail::DeviceSupport noRays = full;
    noRays.rayTracing = false;
    e = selectEffects(s, noRays);
    CHECK(e.reflections == Reflections::Sky && e.indirectLight == IndirectLight::Sky && e.localLightShadows == 0 &&
              e.upscaling == Upscaling::Temporal,
          "without ray tracing: the sky's light, unshadowed local lights, temporal upscaling");
    quench::render::detail::DeviceSupport noVelocity = full;
    noVelocity.velocityTarget = false;
    e = selectEffects(s, noVelocity);
    CHECK(e.rayDenoiser == RayDenoiser::Spatial && e.upscaling == Upscaling::Bilinear,
          "without motion vectors: the spatial denoiser, no temporal upscaling");

    s.pathTracer = true;
    s.upscaling = Upscaling::TemporalDenoised;
    e = selectEffects(s, full);
    CHECK(e.pathTracer && e.pathLive && e.upscaling == Upscaling::TemporalDenoised,
          "the path tracer with the denoising upscaler: a live frame");
    s.upscaling = Upscaling::Temporal;
    e = selectEffects(s, full);
    CHECK(e.pathTracer && !e.pathLive && e.antiAliasing == AntiAliasing::None && e.upscaling == Upscaling::Spatial,
          "the path tracer: no TAA, spatial upscaling in place of the temporal one");
    CHECK(!selectEffects(s, noLighting).pathTracer, "the path tracer needs the lighting shaders");
}

QUENCH_TEST(cascades_cover_the_view) {
    const glm::mat4 view = glm::lookAt(glm::vec3(3, 2, 8), glm::vec3(0, 1, 0), glm::vec3(0, 1, 0));
    const glm::vec3 sun = glm::normalize(glm::vec3(0.4f, 0.8f, 0.3f));
    const float fovY = 1.0f, aspect = 16.0f / 9.0f, nearPlane = 0.1f;
    const CascadeSettings settings{.count = 3, .distance = 60.0f, .mapSize = 1024};
    const Cascades c = computeCascades(view, fovY, aspect, nearPlane, sun, settings);
    REQUIRE(c.count == 3, "count %d", c.count);
    CHECK(c.splits[0] < c.splits[1] && c.splits[1] < c.splits[2], "splits increase: %f %f %f", double(c.splits[0]),
          double(c.splits[1]), double(c.splits[2]));
    CHECK(std::abs(c.splits[2] - 60.0f) < 1e-3f, "last split %f", double(c.splits[2]));
    // Every point of a slice lies inside its cascade (xy in -1..1, depth 0..1).
    const glm::mat4 invView = glm::inverse(view);
    const float tanY = std::tan(fovY * 0.5f), tanX = tanY * aspect;
    float prev = nearPlane;
    for (int i = 0; i < c.count; ++i) {
        for (const float d : {prev, c.splits[std::size_t(i)]})
            for (const float sx : {-1.0f, 1.0f})
                for (const float sy : {-1.0f, 1.0f}) {
                    const glm::vec4 world = invView * glm::vec4(sx * tanX * d, sy * tanY * d, -d, 1.0f);
                    const glm::vec4 p = c.viewProj[std::size_t(i)] * world;
                    // Snapping moves the cascade by up to half a texel.
                    const float edge = 1.0f + 1.0f / 1024.0f;
                    CHECK(std::abs(p.x) <= edge && std::abs(p.y) <= edge && p.z >= 0.0f && p.z <= 1.0f,
                          "cascade %d corner at %f m: %f %f %f", i, double(d), double(p.x), double(p.y), double(p.z));
                }
        CHECK(c.texel[std::size_t(i)] > 0.0f, "texel %d", i);
        prev = c.splits[std::size_t(i)];
    }
    // Texel snapping: moving the camera by a fraction of a texel keeps the world origin on whole texels.
    const glm::vec4 origin = c.viewProj[0] * glm::vec4(0, 0, 0, 1) * 512.0f;
    CHECK(std::abs(origin.x - std::round(origin.x)) < 1e-2f && std::abs(origin.y - std::round(origin.y)) < 1e-2f,
          "origin on the texel grid: %f %f", double(origin.x), double(origin.y));
    CHECK(computeCascades(view, fovY, aspect, nearPlane, sun, {.count = 0}).count == 0, "no cascades");
}

QUENCH_TEST(reversed_perspective_depth) {
    const glm::mat4 p = reversedPerspective(1.0f, 1.5f, 0.1f);
    const auto depth = [&p](float distance) {
        const glm::vec4 c = p * glm::vec4(0.0f, 0.0f, -distance, 1.0f);
        return c.z / c.w;
    };
    CHECK(std::abs(depth(0.1f) - 1.0f) < 1e-6f, "near -> 1: %f", double(depth(0.1f)));
    CHECK(std::abs(depth(0.2f) - 0.5f) < 1e-6f, "2 x near -> 0.5: %f", double(depth(0.2f)));
    CHECK(depth(1e6f) > 0.0f && depth(1e6f) < 1e-6f, "far -> 0: %g", double(depth(1e6f)));
    const glm::mat4 inv = glm::inverse(p);
    CHECK(std::isfinite(inv[0][0]) && std::isfinite(inv[3][2]), "invertible");
}

QUENCH_TEST(subpixel_jitter_cycles) {
    for (std::uint64_t i = 0; i < 16; ++i) {
        const glm::vec2 j = subpixelJitter(i);
        CHECK(std::abs(j.x) <= 0.5f && std::abs(j.y) <= 0.5f, "frame %llu: %f %f", static_cast<unsigned long long>(i),
              double(j.x), double(j.y));
        CHECK(j == subpixelJitter(i + 8), "period 8 at frame %llu", static_cast<unsigned long long>(i));
    }
    CHECK(subpixelJitter(0) != subpixelJitter(1), "frames differ");
}

namespace {

// Every triangle is counter-clockwise seen from outside: its face normal points along the vertex normals.
void checkWinding(const MeshData& mesh, const char* name) {
    REQUIRE(!mesh.vertices.empty() && mesh.indices.size() % 3 == 0, "%s: %zu vertices, %zu indices", name,
            mesh.vertices.size(), mesh.indices.size());
    int wrong = 0;
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
        const Vertex& a = mesh.vertices[mesh.indices[i]];
        const Vertex& b = mesh.vertices[mesh.indices[i + 1]];
        const Vertex& c = mesh.vertices[mesh.indices[i + 2]];
        const glm::vec3 face = glm::cross(b.position - a.position, c.position - a.position);
        // Degenerate at the poles; with FMA contraction the cross product of equal edges is not exactly 0.
        if (glm::length(face) < 1e-6f) continue;
        if (glm::dot(face, a.normal + b.normal + c.normal) <= 0.0f) ++wrong;
    }
    CHECK(wrong == 0, "%s: %d of %zu triangles wound the wrong way", name, wrong, mesh.indices.size() / 3);
}

} // namespace

QUENCH_TEST(mesh_builder_winding) {
    checkWinding(boxMesh(glm::vec3(1.0f, 2.0f, 0.5f)), "box");
    checkWinding(sphereMesh(1.0f, 8, 16), "sphere");
    checkWinding(planeMesh(glm::vec2(2.0f, 3.0f), 4.0f), "plane");
    checkWinding(torusMesh(1.0f, 0.3f, 16, 8), "torus");
    const MeshData box = boxMesh(glm::vec3(1.0f));
    CHECK(box.vertices.size() == 24 && box.indices.size() == 36, "box %zu / %zu", box.vertices.size(),
          box.indices.size());
}

// The builders' tangents are the frame MikkTSpace gives the same mesh (computeTangents), corner by corner (the
// sphere's pole corners have no defined +u and are skipped).
QUENCH_TEST(mesh_builder_tangents_match_mikktspace) {
    const std::pair<MeshData, const char*> meshes[] = {{boxMesh(glm::vec3(1.0f, 2.0f, 0.5f)), "box"},
                                                       {sphereMesh(1.0f, 12, 24), "sphere"},
                                                       {planeMesh(glm::vec2(2.0f, 3.0f), 4.0f), "plane"},
                                                       {torusMesh(1.0f, 0.3f, 24, 12), "torus"}};
    for (const auto& [built, name] : meshes) {
        MeshData mikk = built;
        for (Vertex& v : mikk.vertices) v.tangent = glm::vec4(0.0f);
        computeTangents(mikk);
        REQUIRE(mikk.indices.size() == built.indices.size(), "%s: %zu indices", name, mikk.indices.size());
        float worst = 1.0f;
        int signs = 0, units = 0;
        for (std::size_t i = 0; i < built.indices.size(); ++i) {
            const Vertex& a = built.vertices[built.indices[i]];
            const Vertex& b = mikk.vertices[mikk.indices[i]];
            if (std::abs(a.normal.y) > 0.999f && std::string_view(name) == "sphere") continue;
            worst = std::min(worst, glm::dot(glm::vec3(a.tangent), glm::vec3(b.tangent)));
            if (a.tangent.w != b.tangent.w) ++signs;
            if (std::abs(glm::length(glm::vec3(b.tangent)) - 1.0f) > 1e-4f) ++units;
        }
        CHECK(worst > 0.98f && signs == 0 && units == 0, "%s: smallest dot %f, %d other signs, %d not unit", name,
              double(worst), signs, units);
    }
}

QUENCH_TEST(tone_map_hdr_extends_the_sdr_curve) {
    for (const ToneCurve curve : {ToneCurve::Aces, ToneCurve::Agx}) {
        const char* name = curve == ToneCurve::Aces ? "ACES" : "AgX";
        const HdrKnee knee = hdrKnee(curve);
        CHECK(std::abs(toneCurveScalar(curve, knee.scene) - kHdrKnee) < 1e-4f && knee.slope > 0.0f,
              "%s knee at %f, slope %f", name, double(knee.scene), double(knee.slope));
        float worstSdr = 0.0f, worstBelow = 0.0f;
        for (float s = 1e-3f; s < 1e3f; s *= 1.25f) {
            const glm::vec3 c(s, s * 0.5f, s * 0.1f);
            const glm::vec3 sdr = toneMapSdr(curve, c);
            worstSdr = std::max(worstSdr, glm::length(toneMapHdr(curve, c, 1.0f) - sdr));
            if (s < knee.scene) worstBelow = std::max(worstBelow, glm::length(toneMapHdr(curve, c, 8.0f) - sdr));
        }
        CHECK(worstSdr < 1e-6f, "%s: headroom 1 is the SDR curve (largest difference %g)", name, double(worstSdr));
        CHECK(worstBelow < 1e-6f, "%s: below the knee HDR is the SDR curve (largest difference %g)", name,
              double(worstBelow));
        const float mid = toneMapHdr(curve, glm::vec3(0.18f), 4.0f).g;
        CHECK(std::abs(mid - toneMapSdr(curve, glm::vec3(0.18f)).g) < 1e-6f, "%s: mid grey unchanged (%f)", name,
              double(mid));

        for (const float headroom : {2.0f, 4.0f, 16.0f}) {
            float previous = 0.0f, peak = 0.0f;
            bool monotonic = true, bounded = true;
            for (float s = 1e-3f; s < 1e4f; s *= 1.05f) {
                const float v = toneMapHdr(curve, glm::vec3(s), headroom).g;
                monotonic = monotonic && v >= previous - 1e-6f;
                bounded = bounded && v <= headroom + 1e-5f;
                previous = v;
                peak = std::max(peak, v);
            }
            CHECK(monotonic && bounded, "%s, headroom %g: monotonic %d, at most the headroom %d", name,
                  double(headroom), monotonic, bounded);
            CHECK(peak > headroom * 0.98f, "%s, headroom %g: reaches %f", name, double(headroom), double(peak));
            // C1 at the knee: the slopes on both sides agree.
            const float h = knee.scene * 1e-3f;
            const auto at = [&](float s) {
                const glm::vec3 v = toneMapHdr(curve, glm::vec3(s), headroom);
                return std::max({v.r, v.g, v.b});
            };
            const float below = (at(knee.scene) - at(knee.scene - h)) / h;
            const float above = (at(knee.scene + h) - at(knee.scene)) / h;
            CHECK(std::abs(below - above) < 0.02f * below, "%s, headroom %g: slope %f below the knee, %f above", name,
                  double(headroom), double(below), double(above));
            // A highlight keeps its hue: the channel ratios of the SDR curve.
            const glm::vec3 warm(6.0f, 3.0f, 1.0f);
            const glm::vec3 sdr = toneMapSdr(curve, warm), hdr = toneMapHdr(curve, warm, headroom);
            CHECK(std::abs(hdr.g / hdr.r - sdr.g / sdr.r) < 1e-4f && hdr.r > sdr.r, "%s, headroom %g: %f %f %f", name,
                  double(headroom), double(hdr.r), double(hdr.g), double(hdr.b));
        }
    }
}

QUENCH_TEST(daylight_follows_the_sun) {
    const Daylight noon = daylightFor(skyDirection(60.0f, 0.0f));
    const Daylight low = daylightFor(skyDirection(3.0f, 0.0f));
    const Daylight night = daylightFor(skyDirection(-20.0f, 0.0f));
    CHECK(noon.sunColor.r > 4.0f && noon.environment.exposure == 1.0f, "noon sun %f", double(noon.sunColor.r));
    CHECK(low.sunColor.b < low.sunColor.r * 0.5f, "low sun is warm: %f %f", double(low.sunColor.r),
          double(low.sunColor.b));
    CHECK(night.sunColor == glm::vec3(0.0f) && night.environment.exposure > 2.0f, "night: no sun, more exposure");
    const glm::vec3 d = skyDirection(30.0f, 90.0f);
    CHECK(std::abs(d.y - 0.5f) < 1e-5f && d.x > 0.0f && std::abs(d.z) < 1e-5f, "direction %f %f %f", double(d.x),
          double(d.y), double(d.z));
}

// The tables of the rays: doubled while small, then little more than they hold, and never past the driver's limit.
QUENCH_TEST(ray_table_sizes) {
    using render::detail::rayTableSize;
    constexpr std::uint32_t MiB = 1u << 20, step = 16 * MiB, limit = UINT32_MAX - 255u;
    CHECK(rayTableSize(0, 0, step, limit) == 256, "a placeholder: %u", rayTableSize(0, 0, step, limit));
    CHECK(rayTableSize(256, 5000, step, limit) == 8192, "doubled: %u", rayTableSize(256, 5000, step, limit));
    CHECK(rayTableSize(0, 342 * MiB, step, limit) == 352 * MiB, "the next step: %u",
          rayTableSize(0, 342 * MiB, step, limit));
    CHECK(rayTableSize(304 * MiB, 305 * MiB, step, limit) == 352 * MiB, "an eighth over the last one: %u",
          rayTableSize(304 * MiB, 305 * MiB, step, limit));
    CHECK(rayTableSize(3000 * MiB, 4000 * MiB, step, limit) == 4000 * MiB, "near the end of the range: %u",
          rayTableSize(3000 * MiB, 4000 * MiB, step, limit));
    CHECK(rayTableSize(0, limit - 3, step, limit) == limit, "not past it: %u", rayTableSize(0, limit - 3, step, limit));
    CHECK(rayTableSize(0, limit + 1, step, limit) == 0, "over it");
    std::uint32_t size = 0, tables = 0;
    for (std::uint32_t bytes = 0; bytes <= 400 * MiB; bytes += MiB / 2) {
        if (size > 0 && bytes <= size) continue;
        size = rayTableSize(size, bytes, step, limit);
        ++tables;
        CHECK(size >= bytes, "%u bytes do not fit into %u", bytes, size);
        CHECK(bytes < 128 * MiB || size <= bytes + bytes / 8 + step, "%u bytes take %u", bytes, size);
    }
    CHECK(tables < 40, "a table that grows by 0.5 MiB to 400 MiB is made %u times", tables);
}
