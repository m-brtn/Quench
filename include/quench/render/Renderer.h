#pragma once

// The standard frame: sun shadow cascades, the main HDR pass with reversed depth (surfaces, sky, transparent
// surfaces), motion vectors and temporal anti-aliasing, bloom, tone mapping and FXAA, drawn from a render::Scene into
// a target texture. Games add their own passes at fixed stages (addPass) and their own material shading as surface
// shaders (addSurface, quench/Surface.hlsli). Each effect falls back by device capability (effects()), never by
// platform. docs/render.md describes the frame and the shader interface.

#include <quench/core/Result.h>
#include <quench/gpu/Device.h>
#include <quench/render/Cascades.h> // kMaxCascades
#include <quench/render/Handles.h>
#include <quench/render/Scene.h>
#include <quench/render/ToneMap.h> // ToneCurve

#include <quench/SceneUniforms.h>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace quench::render {

namespace detail {
struct RendererImpl;
}

enum class AntiAliasing : std::uint8_t { None, Fxaa, Taa };

// How translucent casters (ShadowMode::Translucent) shadow the sun's light.
enum class TranslucentShadows : std::uint8_t {
    // A transmittance map per cascade (Rgba16Float, half the shadow map size, made when a frame first has translucent
    // casters): smooth and tinted by the casters' hue; receivers in front of a caster stay lit.
    Map,
    // The opacity dithered into the depth map and smoothed by the shadow filter: grey and grainy, overlapping
    // translucent casters shadow like the most opaque of them. The fallback where the map cannot be drawn.
    Dithered,
};

// How the sun's shadows are made.
enum class SunShadows : std::uint8_t {
    // Cascaded shadow maps (shadowCascades, shadowMapSize, shadowDistance, shadowFilter, translucentShadows).
    ShadowMaps,
    // Rays from every pixel toward the sun's disc against the scene's casters (gpu::Caps::rayTracing; falls back to
    // ShadowMaps): exact contact shadows, soft by the sun's angular size, cut-outs and translucent tints as the maps
    // have them. docs/render.md, "Ray-traced shadows".
    RayTraced,
};

// Ambient occlusion of the sky and ambient light.
enum class AmbientOcclusion : std::uint8_t {
    None,
    // Rays over the hemisphere of each pixel (gpu::Caps::rayTracing); falls back to ScreenSpace with
    // RenderSettings::screenSpaceFallbacks, else to None.
    RayTraced,
    // GTAO from the depth of the opaque surfaces (a depth prepass where nothing is traced) at half resolution:
    // occlusion by what is on the screen within occlusionRadius, cheaper than the rays. Needs a depth buffer the
    // device can sample; else None.
    ScreenSpace,
};

// How a frame rendered below the target's size (renderScale < 1) is scaled up.
enum class Upscaling : std::uint8_t {
    Bilinear, // in tone mapping
    Spatial,  // MetalFX spatial upscaling after anti-aliasing (gpu::Caps::spatialUpscaling; else Bilinear)
    // MetalFX temporal upscaling from the jittered frame, its depth and motion, in place of TAA's resolve (also at
    // renderScale 1: anti-aliasing only). Needs TAA's inputs and gpu::Caps::temporalUpscaling; else Bilinear.
    Temporal,
    // MetalFX's temporal denoising upscaler: the frame with its traced effects undenoised, its depth, motion and a
    // G-buffer (albedos, normal, roughness), denoised and scaled up in one pass, in place of TAA and the engine's
    // denoiser (gpu::Caps::denoisedUpscaling, ray tracing; else Temporal with the engine's denoiser).
    TemporalDenoised,
};

// How surfaces read the mip levels of their textures (RenderSettings::textureFilter).
enum class TextureFilter : std::uint8_t {
    Bilinear,  // the nearest level: cheapest, with a visible step where the level changes
    Trilinear, // blended between two levels: no steps, but blurred where a surface is seen at a shallow angle
    // Several taps along the long side of the pixel's footprint, RenderSettings::textureAnisotropy at most: floors,
    // roads and walls stay sharp towards the horizon.
    Anisotropic,
};

// How the noise of the traced effects (soft and local light shadows, ambient occlusion, reflections, indirect light)
// is filtered before the surfaces read them.
enum class RayDenoiser : std::uint8_t {
    // A depth-aware blur of each frame (3 x 3 for the sun's penumbrae, 5 x 5 for the occlusion); TAA averages the
    // rest. Reflections and indirect light get the a-trous filter only.
    Spatial,
    // A history per effect, reprojected with the motion vectors and dropped where the depth disagrees, clamped to the
    // spread of the new samples, then a-trous filtering weighted by the surface's plane (docs/render.md,
    // "Denoising"). Needs the motion vector inputs (else Spatial).
    Temporal,
};

// How surfaces below RenderSettings::reflectionRoughness reflect their surroundings.
enum class Reflections : std::uint8_t {
    Sky, // the sky, blurred toward the ambient light with roughness (all surfaces)
    // One ray per pixel along the GGX lobe; hits lit by the sun with shadows (gpu::Caps::rayTracing). Falls back to
    // ScreenSpace with RenderSettings::screenSpaceFallbacks, else to Sky.
    RayTraced,
    // A ray per 2 x 2 pixels along the GGX lobe, marched through the depth of the opaque surfaces (a prepass with
    // a G-buffer where nothing is traced); a hit takes its color from the previous frame's image, so only what was
    // on the screen is reflected, and the sky's reflection stays where nothing is hit. Needs a depth buffer the
    // device can sample; else Sky.
    ScreenSpace,
};

// The light that reaches surfaces from other surfaces and the sky (the diffuse part; reflections are separate).
enum class IndirectLight : std::uint8_t {
    Sky, // Environment::skyAmbient and groundAmbient by the normal's direction
    // A grid of 16 x 8 x 16 probes around View::probeCenter (probeSpacing apart; in probeCascades cascades, each
    // twice as far apart as the one before), traced every frame or in turns (probeUpdatePeriod): one bounce from the
    // surfaces around them and more through the grid's history, with visibility so light does not leak through walls
    // (DDGI). Smooth, some frames behind changes. gpu::Caps::rayTracing; else Sky.
    Probes,
    // One ray per pixel over the hemisphere, its hits lit with the probe grid (also running): contact detail the grid
    // is too coarse for. gpu::Caps::rayTracing; else Sky.
    RayTraced,
    // At half resolution, integrate radiance from nearby visible surfaces. The sky lights the uncovered
    // directions. Needs a sampleable depth buffer and half-float targets, else Sky.
    ScreenSpace,
    // Cover the directions beyond the screen gather with the probe grid. With only one technique available
    // uses that one, with neither Sky. The screen and per-pixel traced terms share one surface binding.
    Hybrid,
    // Probes on the surfaces the screen shows, one per 8 x 8 pixels with 9 rays each, smoothed over their neighbours
    // and the frames (docs/render.md, "Screen probes"). They keep the direction of the light: it shades normal maps,
    // comes through leaves from behind and dims the sky in rough reflections where the sky is hidden. A hit that the
    // screen shows takes its light from the last frame, others are lit on their own with the probe grid (also
    // running), which lights the transparent surfaces too. gpu::Caps::rayTracing and motion vectors, else ScreenSpace,
    // else Sky.
    Gather,
};

// The clouds of the scene's weather (Scene::setWeather; docs/weather.md).
enum class Clouds : std::uint8_t {
    Off,
    // A 2D layer 400 m over the cloud base from the same weather (its coverage and cirrus), lit by the sun and the sky:
    // the fallback of Volumetric and the cheap setting.
    Layer,
    // Raymarched clouds, from fair-weather cumulus to cumulonimbus and stratus, after the weather's cloud types, lit
    // by the sun and the sky (sunsets tint them), at cloudResolution and accumulated over frames. Needs sampled 3D
    // textures of Rgb10a2Unorm and R16Float (drawn as 2D textures and copied) and Rgba16Float targets; else Layer.
    Volumetric,
    // The same clouds at a fraction of Volumetric's price: marched in coarser steps, and from their map from above
    // alone. They have tops, sides, bases and shades, but smoother flanks. Needs what Volumetric does; else
    // Layer.
    Relief,
};

// Whether clouds of a mode stand in the air as bodies, rather than as one sheet.
constexpr bool marchedClouds(Clouds clouds) { return clouds == Clouds::Volumetric || clouds == Clouds::Relief; }

// The rain of the scene's weather (Scene::setWeather; docs/weather.md, "Rain"), where its precipitation falls: streaks
// near the camera with splashes on what they hit, the rain occlusion map that keeps them and the wetness from under
// roofs, wet surfaces with puddles and ripples, and (with clouds) the rain's shafts below raining clouds seen from
// afar. The levels differ in how many streaks and splashes there are and how far around the camera, and in the shafts'
// steps; Low has no splashes.
enum class Rain : std::uint8_t { Off, Low, Medium, High };

// The snow of the scene's weather (docs/weather.md, "Snow"), where its precipitation falls as snow
// (weather::Weather::snowShare): flakes near the camera that flutter and drift with the wind, the snow cover the
// weather remembers on surfaces that face up and that the snow reaches (the rain occlusion map), and (with clouds and
// RenderSettings::rainShafts) the shafts of snow from afar, denser and softer than the rain's. The levels differ in how
// many flakes there are and how far around the camera, and in the shafts' steps.
enum class Snow : std::uint8_t { Off, Low, Medium, High };

// Where the scene's particle systems are stepped (Scene::addParticles; docs/particles.md). Their spawns are made on the
// CPU either way; their particles live in the scene's slots on the GPU (stepped by a compute pass, one dispatch per
// system) or on the CPU (particles::Simulation, the same functions, uploaded every frame). The trails are built on
// the CPU.
enum class ParticleSimulation : std::uint8_t {
    Off, // no particles or trails drawn, none stepped
    Gpu, // a compute pass where the device has compute shaders (gpu::Caps::computeShaders); else Cpu
    Cpu,
};

// The scene's water (Scene::setWater; docs/water.md): a sea whose waves are evaluated every frame and drawn after the
// opaque surfaces and the sky. The levels differ in the modes of the waves' cascades (64, 128 or 256 per side: how
// short the shortest waves in the textures are, and how finely the long ones are sampled) and in the cells of the
// rings of its surface (as many per side; the nearest cells 0.5, 0.25 or 0.125 m).
enum class Water : std::uint8_t { Off, Low, Medium, High };

// How a water with an end (WaterDesc::halfExtent) shows what lies under it at Medium and High (docs/water.md, "Seen
// to the floor").
enum class WaterRefraction : std::uint8_t {
    // The line of sight bent at the surface is followed through the frame's depth, and the floor's picture is taken
    // from the frame's image: only what the image shows can be seen under the water, so the floor behind the wall
    // the viewer stands at, under a float or below the screen's edge is a stretched neighbour.
    Screen,
    // A ray per pixel, bent at the water's level and traced into the scene, lit where it lands (gpu::Caps::rayTracing
    // and the ray query shaders, as Reflections::RayTraced; else Screen). The waves move the place a pixel reads.
    RayTraced,
};

// Ray-traced shadows of at most this many local lights per frame (RenderSettings::localLightShadows).
inline constexpr int kMaxRayLocalShadows = 4;
// Cascades of the probe grid (RenderSettings::probeCascades).
inline constexpr int kMaxProbeCascades = 4;

// Shared view-space range in metres. Only blur is automatic. The game supplies alternate
// meshes and chooses which purely decorative animations may settle into their rest pose.
struct DistanceDetail {
    float start = 35.f;
    float end = 110.f;
    bool blur = false;
    float lodScale = 1.f; // multiplier on a mesh's normal switch distance at the far end
    bool stopMotion = false;

    bool valid() const { return start >= 0.f && end > start; }
    float weight(float depth) const {
        if (!valid()) return 0.f;
        const float t = std::clamp((depth - start) / (end - start), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }
    bool reduced(float depth, float distance, float switchDistance, bool wasReduced) const {
        const float scale = 1.f + (std::clamp(lodScale, 0.f, 1.f) - 1.f) * weight(depth);
        const float limit = switchDistance * scale * (wasReduced ? 0.88f : 1.f);
        return distance > limit;
    }
    float motion(float depth) const { return stopMotion ? 1.f - weight(depth) : 1.f; }

    friend bool operator==(const DistanceDetail&, const DistanceDetail&) = default;
};

struct RenderSettings {
    float renderScale = 1.0f; // 3D resolution relative to the target, 0.25..1 (scaled up by `upscaling`)
    Upscaling upscaling = Upscaling::Bilinear;
    // The filter of the materials' textures, for a game's graphics menu. May change every frame.
    TextureFilter textureFilter = TextureFilter::Anisotropic;
    // 1..16 taps with Anisotropic. A floor seen from h metres up stays sharp to about h times this many metres.
    float textureAnisotropy = 4.0f;
    // Added to the mip level: below 0 sharper and less steady, above 0 softer. Needs gpu::Caps::samplerLodBias.
    float textureMipBias = 0.0f;
    // With a temporal upscaler below renderScale 1, read the levels that suit the target's size (a bias of
    // log2(renderScale)): the upscaler gathers that detail from the jittered frames. Off: those of the smaller frame.
    bool textureUpscaleBias = false;
    // 0..1: calms patches that flash as a whole from frame to frame. Slats, gratings and railings whose spacing nears a
    // pixel are met all on their lit side in one jittered frame and all in their gaps in the next, which neither TAA
    // nor a temporal upscaler can average. Works on the image before them (needs one of them). 0: off, no cost.
    float flickerFilter = 0.0f;
    SunShadows sunShadows = SunShadows::ShadowMaps;
    int shadowCascades = 3; // 0..kMaxCascades; 0: no sun shadows (also no ray-traced ones)
    std::uint32_t shadowMapSize = 2048;
    float shadowDistance = 80.0f; // m: the far end of the last cascade; ray-traced: skinned casters this near
    int shadowFilter = 2;         // 0: one tap, 1: four taps, 2: twelve Poisson taps
    TranslucentShadows translucentShadows = TranslucentShadows::Map;
    // Ray-traced shadows: rays per pixel toward the sun's disc (1..8; the denoise pass and TAA average them), and
    // the disc's size as a multiple of Environment::sunAngularRadius (0: hard shadows).
    int shadowRays = 2;
    float shadowSoftness = 1.0f;
    // m from the eye: up to here ray-traced shadows also trace what faces away from the sun, from its far side, for
    // leaves and cloth that let light through (QUENCH_SURFACE_BACKLIGHT). 0: it gets no sunlight, as a wall does.
    float backlightRange = 0.0f;
    AmbientOcclusion ambientOcclusion = AmbientOcclusion::None;
    int occlusionRays = 2;        // 1..8 per pixel (ScreenSpace: slices per pixel, each with 4 steps to either side)
    float occlusionRadius = 1.0f; // m
    float occlusionStrength = 1.0f;
    // Where a ray-traced effect cannot run (no gpu::Caps::rayTracing, no ray query shaders in the build): its
    // screen-space version (AmbientOcclusion::ScreenSpace in place of none, Reflections::ScreenSpace in place of the
    // sky's). Off: those fallbacks cost nothing.
    bool screenSpaceFallbacks = false;
    // Ray-traced shadows of the frame's nearest local lights with castsShadows (0..kMaxRayLocalShadows; one ray per
    // pixel and light, soft by LightDesc::sourceRadius; gpu::Caps::rayTracing, else localShadowMapSize's maps).
    int localLightShadows = 0;
    // The lamps' images in smooth surfaces (LightDesc::highlightRange) are shadowed by what hides the lamp: one of the
    // four channels of the local lights' ray-traced shadows, in a frame that traces rays at all and has no local
    // light shadow maps (lights with ray-traced shadows of their own then get three at most). Off, or without ray
    // tracing: the surface's ambient occlusion only.
    bool lampImageShadows = true;
    // Where those shadows cannot be ray traced: shadow maps of this many texels per side (64..4096) for the lights
    // among them: one per spot light and six per point light (the faces of a cube), filtered over 4 x 4 texels; six
    // per area light (five for a one-sided rect or disk), soft by the shape's size. 0: unshadowed there.
    std::uint32_t localShadowMapSize = 0;
    // Keep local shadows on the raster path even on ray tracing devices. Requires a nonzero
    // map size and depth arrays. No effect on the sun, occlusion or reflections.
    bool localShadowMapsOnly = false;
    Reflections reflections = Reflections::Sky;
    float reflectionRoughness = 0.5f; // traced (or screen-space) reflections up to this roughness, the sky's above
    // Optional distance from the eye (m) within which to trace reflections, those of panes too. Farther surfaces
    // mirror the sky, over the outer fifth both. 0: everywhere. With indirectRange a frame without a surface in reach
    // of either traces nothing (RenderStats::raysIdle): a map seen from high above pays for neither.
    float reflectionRange = 0.0f;
    // Frames after the last one that wanted traced rays until their data on the GPU is freed: the acceleration
    // structures, the copies of the meshes that hits read and the hit textures (RenderStats::rayMemoryBytes; hundreds
    // of MiB in a large scene). The next frame that traces builds everything again at once, a hitch of its own. A
    // frame with RenderStats::raysIdle still wants rays. 0: keep the data.
    std::uint32_t rayHoldFrames = 600;
    // The most material textures that ray hits can read, in each of two arrays: colors and glow, and roughness, metal
    // and relief (1..2048). Each is a copy of 256 x 256 texels with its mip levels, 0.33 MiB. The arrays grow with what
    // the scene uses and never beyond this. When more are wanted (RenderStats::hitColorTexturesWanted and
    // hitDataTexturesWanted), the masks of cut-outs come first, then what is largest from the eye, and the other hits
    // have their material's values only. A change makes an array that is too large again, in one longer frame: set it
    // when a scene is loaded.
    std::uint32_t rayHitTextures = 64;
    IndirectLight indirectLight = IndirectLight::Sky;
    // Radius of the diffuse screen gather in meters (0.1..10). Off-screen and distant light comes from
    // the sky or probes. Smaller radii emphasize contact rather than color bleeding across a room.
    float screenBounceRadius = 2.2f;
    // Optional distance from the eye (m) within which to evaluate ScreenSpace, Hybrid or Gather. Fade out over
    // the outer fifth. 0 keeps the entire view. This also bounds the extra depth pass and the caster set of the
    // probes' rays when those passes have no other clients. Distant objects then do not occlude
    // probe rays. Other traced passes such as sun shadows always keep their complete caster set.
    float indirectRange = 0.0f;
    // Positive camera radius (metres) fades screen-space occlusion and reflections over its last
    // quarter. Limits their depth pass only when every other consumer also has a finite reach.
    // Sky reflections, shadow maps and colour draws keep the full view. Zero is unbounded.
    float screenSpaceRange = 0.0f;
    float probeSpacing = 2.0f; // m between the probes of the grid (its first cascade)
    // 1..kMaxProbeCascades grids of 16 x 8 x 16 probes around the same point, each twice the spacing of the one
    // before: a surface takes the finest one around it (dense light near the point, coarse light far), blended into
    // the next over a cell. Each costs as much as the first.
    int probeCascades = 1;
    // Probes inside geometry move out through the nearest back face, probes nearer than a fifth of the spacing to a
    // surface move away from it, at most 45 % of the spacing from their place (DDGI relocation): fewer dark probes
    // in walls and floors that a grid's fixed places put there.
    bool probeRelocation = false;
    // Probes with no surface near them (or stuck in geometry) for 8 updates in a row trace a quarter of their rays and
    // are left out of the shading until a ray finds a surface near them again (DDGI classification): the grid's
    // empty air and solid ground cost less.
    bool probeClassification = false;
    // The probe grid traces 1 / probeUpdatePeriod of its probes per frame (1, 2, 4 or 8; other values round down to
    // one of them), every probe once in that many frames: the grid's cost falls about as much, and it follows a
    // change of light that many times more slowly. A probe that comes into the grid as it scrolls is left out of the
    // shading until its turn.
    int probeUpdatePeriod = 1;
    RayDenoiser rayDenoiser = RayDenoiser::Temporal;
    // The reference path tracer (gpu::Caps::rayTracing): every frame adds one path per pixel to a running mean of
    // the scene's light, until pathSamples or a change of the camera, the scene or the settings, in place of the
    // whole frame up to bloom (no TAA, no game passes before PostHdr). For comparing the real-time effects with.
    // With Upscaling::TemporalDenoised each frame is finished by itself instead: docs/render.md, "Path tracer".
    bool pathTracer = false;
    int pathBounces = 4;    // 1..16
    int pathSamples = 1024; // the mean stops changing after this many
    AntiAliasing antiAliasing = AntiAliasing::Taa;
    float sharpen = 0.25f; // after TAA, 0..1
    // A surface shades only the local lights that reach its tile of the screen (20 x 12 tiles). Off: every pixel
    // shades every light of the frame, as before 2026-11-14 (to compare the cost; the picture is the same).
    bool lightTiles = true;
    bool bloom = true;
    float bloomStrength = 0.05f;
    float bloomThreshold = 1.6f; // linear HDR value where bloom starts (soft knee)
    // The sun in the picture dazzles the lens (0: off, 1: as much as a clean lens or an eye): a veil of light around
    // it, a star of eight soft rays, and sunGhosts times the reflections between the lenses on the line through the
    // middle of the picture. It dims as something covers the sun's disc, be it a palm, a sail or thin cloud. Drawn
    // with the bloom, not without it and not by the path tracer.
    float sunGlare = 0.0f;
    float sunGhosts = 1.0f;
    bool sky = true;            // false: the background is clearColor
    glm::vec3 clearColor{0.0f}; // linear HDR
    // The clouds of the scene's weather (Scene::setWeather), drawn in the sky (with `sky`). Off by default.
    Clouds clouds = Clouds::Off;
    float cloudResolution = 0.5f; // Volumetric: the march's share of the render size per side, 0.25..1
    // Volumetric: each frame's march blended into the previous ones' (reprojected): less noise, so fewer steps do.
    bool cloudTemporal = true;
    // Volumetric: how fine the march's steps are, 8..256 (a ray takes up to about four times as many). Relief takes 24
    // at most.
    int cloudSteps = 64;
    // A closed cover lets a third of a clear day's light through under stratus and a tenth under a storm. How far the
    // exposure follows it: 0 not at all (the ground is that much darker), 1 so that the ground stays as bright.
    float cloudAdaptation = 0.35f;
    // The eye gets used to the dark: a picture that is dark as a whole (inside a wood or a cabin, under a bridge) is
    // shown brighter, up to 2.6 times. 0: never, 1: as bright as an ordinary one. It opens within about a second,
    // closes faster and starts over at a cut. Pictures of ordinary brightness stay as the exposure has them.
    float eyeAdaptation = 0.0f;
    // Fraction of each stop above middle grey counted by the eye's meter, 0..1. Reduce it to expose a dim
    // foreground against a window. Only the meter changes. Bright pixels still receive the full gain.
    float eyeHighlightWeight = 1.0f;
    // The clouds shade the sun's light on surfaces (a map 24 km across around the camera; farther away the share of it
    // that the cover around the camera lets through).
    bool cloudShadows = true;
    // Allow high tactical views through clouds. The sky, lighting and reflections remain active.
    bool cloudsOverScene = true;
    // Clouds::Volumetric and Relief in a storm. From below, a wind-driven deck with shafts through its gaps, in the
    // sky, in its reflection and over slopes that rise into it. From the weather's cloud base up, the marched clouds: a
    // closed bank with towers standing out of it, under ice. The weather map still controls precipitation and cloud
    // shadows.
    bool stormSky = false;
    // Volumetric clouds and those in relief in bands sheared by the wind, with a humid marine boundary layer.
    // The storm deck takes precedence when both are enabled.
    bool marineClouds = false;
    // The height (m) of the ground the clouds' shadow falls on: the map holds the light the clouds above this height
    // let through, and a surface reads it where its line toward the sun meets that height. Surfaces near it are shaded
    // right (one far above it also takes the shadow of the clouds below it, one far below misses those above it). A
    // game whose ground lies high (isles above a sea of clouds, mountains) sets its ground's height.
    float cloudShadowHeight = 0.0f;
    // With clouds: a cube of the sky with its clouds (texels per side, 16..512; 0: none, surfaces reflect the sky
    // without them), and how many of its faces are drawn again each frame (1..6).
    std::uint32_t skyCubeSize = 64;
    int skyCubeFacesPerFrame = 6;
    // With clouds: the weather's lightning (weather::Weather::strikes within 30 km) lights the clouds around each
    // flash and, the nearer it is, the scene's ambient light, as it flickers (weather::Weather::flash). The storm sky
    // draws the brightest bolt. The game plays the thunder (audio::WeatherAudio::strike). Off by default.
    bool lightning = false;
    // The rain of the scene's weather. Off by default. The wetness and puddles on surfaces come with any level; the
    // shafts need clouds (they read the clouds' weather map) and can be left out; the rainbow shows where the sun
    // shines on rain in front of a viewer with the sun behind them (it rarely does).
    Rain rain = Rain::Off;
    bool rainShafts = true;       // also the snow's shafts
    float rainShaftDensity = 1.f; // optical density multiplier, independent of local drops, flakes and wetness
    bool rainbow = false;
    // The snow of the scene's weather. Off by default (then the weather's snow is not drawn: neither as snow nor as
    // rain). The snow cover on surfaces comes with any level.
    Snow snow = Snow::Off;
    // The scene's particle systems and trails, drawn after TAA and upscaling (they glow through bloom). Changing
    // where they are stepped restarts every system.
    ParticleSimulation particles = ParticleSimulation::Gpu;
    // Times every system's spawn rate (quality presets: fewer particles on slow devices); not bursts.
    float particleDensity = 1.0f;
    // The scene's water. Its waves are evaluated by compute passes where the device has compute shaders; without
    // them, or with waterCompute off, on the CPU with 64 modes per side at most.
    Water water = Water::Medium;
    bool waterCompute = true;
    // What stands over the water mirrored in it, where the image shows it (a march through the depth of what was
    // drawn before the water: Medium and High; off, and where the march finds nothing, the sky's reflection only).
    // A water with an end follows the line of sight bent at its surface to its floor at Medium and High either way.
    bool waterReflections = true;
    // Trace reflections from nearby waves. Requires waterReflections and Medium or High water.
    // Misses and distant water keep the screen-space and sky fallbacks.
    bool waterRayReflections = false;
    // On the open sea, filter the reflected scene over short waves. Applies to screen and ray hits.
    // Sky, sun, refraction and bounded water keep their own normals.
    bool waterReflectionFilter = false;
    // What stands near the camera hides the shores behind it from the image that the open sea mirrors: the wing of an
    // aircraft, a boat. With this over 0 the solid things that lie wholly within so many metres of the camera are drawn
    // last, and the sea keeps a second image from before them for what they hide (with waterReflectionFilter;
    // docs/water.md, "The scene's reflection"). RenderStats::waterNearInstances counts them.
    float waterNearReach = 0.0f;
    // What a water with an end shows of its floor: the frame's image, or what rays bent at its level meet (on a
    // device that traces rays; docs/water.md, "The floor by rays"). RenderStats::waterFloorTraced says which.
    WaterRefraction waterRefraction = WaterRefraction::Screen;
    // The sun's light gathered by the waves into bright lines on what lies under the water (Medium and High).
    bool waterCaustics = true;
    // The wakes of the bodies a game adds (Scene::addWake): their waves and foam in a shared local map.
    bool waterWakes = true;
    // Surf on steep shores, where the scene has it (Scene::setWaterSurf), and the water of its blows and of
    // Scene::burstWater. Its maps, its march and its drops follow `water`.
    bool waterSurf = true;
    ToneCurve toneCurve = ToneCurve::Aces;
    float vignette = 0.28f;
    bool dither = true;
    DistanceDetail distanceDetail{};
    bool occlusionCulling = false; // camera only, against Scene::setOccluders, each alone and all together
    // The farthest a surface's vertex function moves a vertex (m), such as a crown in the wind. With it instances of
    // these surfaces are culled behind the occluders as well. Without it they are always drawn.
    std::optional<float> occlusionPadding{};
    bool gpuClusterCulling = false;       // prefer compute and indexed indirect draws when clusterCulling is enabled
    bool clusterCulling = false;          // also cull hidden subtrees of active cluster LOD meshes
    bool gpuClusterLod = false;           // batched compute selection and indirect draws per compatible run
    bool gpuPageRequests = true;          // async demand for bound rigid pages on native GPU-driven views
    bool gpuDrivenClusters = false;       // native command lists for rigid opaque batches when GPU LOD is enabled
    bool clusterLodAudit = false;         // also estimate GPU cuts on the CPU for comparison counters
    bool clusterLodHiZ = true;            // scene depth with native lists, authored occluders otherwise
    bool clusterVisibilityBuffer = false; // native solid instance IDs before material shading, replaces Hi-Z
    bool clusterLodAdaptiveHiZ = false;   // sample the benefit and suspend temporal Hi-Z when it does not pay: below
                                          // 4 % hidden triangles for a still eye, below half for a moving one
    // Without a depth prepass native lists start from the last frame's opaque depth. After the eye moved, what that
    // depth rejects is tested again with this frame's, and drawn when it shows.
    bool clusterLodTemporalHiZ = false;
    // Aggregate live LOD buffer descriptors, including staging, ranges, draw arguments and Hi-Z.
    // Excludes original mesh assets, driver allocations and in-flight retired resources. Zero selects 96 MiB.
    std::uint32_t clusterWorkspaceBytes = 0;
    std::uint32_t clusterLodBudgetBytes = 0; // compact indices, 0 scales with render area, max 128 MiB
    float clusterLodErrorPixels = 0; // positive: projected error budget at render resolution, zero: original geometry
    float shadowLodMinDepth = 0.f;   // protect all cascades starting closer than this view depth in metres
    bool shadowLod = false;          // Scene::setShadowMesh, sun cascades beyond the first
    // Vertex budget for surface_deform_cs (64 bytes per vertex, capped at 2M). Zero uses vertex shaders only.
    std::uint32_t surfaceVertexBudget = 0;
    bool cacheStaticShadows = false; // reuse unchanged rigid depth under moving casters

    // Casters whose radius is a smaller share of their distance from the eye stay out of the sun cascades beyond the
    // first: a few texels there and a few pixels on the screen (0: every caster is drawn).
    float shadowCasterMinSize = 0.0f;
    // Cull sun casters against camera slices. Without padding, only rigid casters in standard scenes qualify.
    bool shadowCasterCulling = true;
    // Explicit allowance in metres for motion beyond bounds and custom shadow lookups across the scene.
    std::optional<float> shadowCasterPadding{};

    friend bool operator==(const RenderSettings&, const RenderSettings&) = default;
};

// What the renderer runs after the device fallbacks: an effect the device cannot run is replaced (TAA by FXAA) or
// left out (shadows), with a log line when it changes.
struct ActiveEffects {
    // RayTraced needs gpu::Caps::rayTracing and the ray query shaders in the build (cmake/QuenchDxc.cmake).
    SunShadows sunShadows = SunShadows::ShadowMaps;
    int shadowCascades = 0;        // 0: no shadow maps (disabled, ray traced, or no depth texture array to sample)
    bool shadowDepthClamp = false; // casters in front of the cascade are clamped, not clipped (gpu::Caps::depthClamp)
    // Map needs an Rgba16Float texture array the device can render to and sample; otherwise Dithered.
    TranslucentShadows translucentShadows = TranslucentShadows::Dithered;
    AmbientOcclusion ambientOcclusion = AmbientOcclusion::None;
    // The traced lighting needs gpu::Caps::rayTracing and the ray query shaders, like RayTraced shadows; the path
    // tracer replaces the frame's lighting (the other traced effects are not run then).
    int localLightShadows = 0;
    // Local lights with shadow maps in place of traced shadows (RenderSettings::localShadowMapSize, without ray
    // tracing; needs a depth texture array to sample, like the cascades).
    int localShadowMaps = 0;
    Reflections reflections = Reflections::Sky;
    IndirectLight indirectLight = IndirectLight::Sky;
    bool pathTracer = false; // then no TAA and no temporal upscaling, but for pathLive
    bool pathLive = false;   // the path tracer's frame is finished by the denoising upscaler: for play, not a mean
    RayDenoiser rayDenoiser = RayDenoiser::Spatial;
    // With Upscaling::Temporal and TemporalDenoised: Taa's jitter, the upscaler resolves.
    AntiAliasing antiAliasing = AntiAliasing::None;
    Upscaling upscaling = Upscaling::Bilinear;
    bool bloom = false;
    // Volumetric and Relief fall back to Layer where the device lacks a format (Clouds::Volumetric); clouds need
    // RenderSettings::sky. Drawn in frames whose scene has a weather. What a frame drew is in RenderStats::clouds:
    // there Volumetric also gives way to Relief, and that to Layer, when there is no memory for their textures.
    Clouds clouds = Clouds::Off;
    bool skyCube = false; // needs an Rgba16Float cube the device can render to and sample
    // Rain and snow need Rgba16Float targets the device can sample (the weather maps) and a depth texture to sample
    // (the occlusion map, as the cascades); their shafts also clouds. Drawn in frames whose scene has a weather.
    Rain rain = Rain::Off;
    bool rainShafts = false;
    Snow snow = Snow::Off;
    // Particles need a depth texture to sample (they are drawn after TAA, tested against the scene's depth) and their
    // pipelines; Gpu also compute shaders and the step's pipeline, else Cpu. None in the path tracer's frame.
    ParticleSimulation particles = ParticleSimulation::Off;
    // The water needs a depth texture to sample, 16-bit float texture arrays and an R32Float target to render to
    // and its pipelines; its waves on the GPU also compute shaders and their pipelines, else they are evaluated on
    // the CPU. None in the path tracer's frame.
    Water water = Water::Off;
    bool waterCompute = false;
    bool waterRayReflections = false;
    WaterRefraction waterRefraction = WaterRefraction::Screen;

    friend bool operator==(const ActiveEffects&, const ActiveEffects&) = default;
};

// A surface shader built with quench_add_shaders() from a file that includes quench/SurfaceEntries.hlsli.
struct SurfaceDesc {
    const ShaderBlob* vertexShader = nullptr;   // surface_vs
    const ShaderBlob* fragmentShader = nullptr; // surface_fs
    // surface_basic_fs: surface_fs without the area lights and anisotropy, drawn in frames without area lights for
    // materials without anisotropy. Without it surface_fs draws everything, paying for those paths in every pixel.
    const ShaderBlob* basicFragmentShader = nullptr;
    // surface_local_shadows_fs: surface_fs with the local lights' shadow maps (RenderSettings::localShadowMapSize),
    // drawn in frames that have them. Without it the surface's local lights stay unshadowed in those frames.
    const ShaderBlob* localShadowFragmentShader = nullptr;
    // surface_shadow_vs, for surfaces with QUENCH_SURFACE_VERTEX: their shadows move as they do. It also tells the
    // ray tracing that the surface is drawn away from its mesh, which is what the rays meet: they pass the back of
    // its single-sided instances (docs/render.md, "Surface shaders").
    const ShaderBlob* shadowVertexShader = nullptr;
    // The shadows of cut-out and translucent materials of this surface: surface_shadow_fs and
    // surface_transmittance_fs. Without them those shadows take the standard surface's opacity (base color alpha
    // times texture 0 alpha times the vertex color alpha).
    const ShaderBlob* shadowFragmentShader = nullptr;
    const ShaderBlob* transmittanceShader = nullptr;
    // surface_gbuffer_fs: the surface's normal, roughness, albedo and metallic for the traced reflections, indirect
    // light and the denoising upscaler. Without it the standard surface's are written (the material's values), and
    // what the surface cuts out on its own is not cut out of the depth that these effects read. The main pass starts
    // from that depth only when every custom opaque surface the prepass draws has this entry
    // (RenderStats::depthReused). A function that discards by itself also defines QUENCH_SURFACE_CUT (docs/render.md).
    const ShaderBlob* gbufferShader = nullptr;
    // The ray hits of this surface's materials (traced reflections, indirect light, the probe grid, the path tracer)
    // shaded by its function: the table of a quench_add_ray_hits() set that lists the surface's file, and the file's
    // number in it (from 1, in the order of SURFACES). A renderer takes one set: every surface names the same.
    // Without them (or where the set has no pipelines) its hits take the standard surface (the material's values).
    const ShaderTable* rayHitShaders = nullptr;
    std::uint32_t rayHit = 0;
    std::string_view name{};
    const ShaderBlob* deformShader = nullptr; // surface_deform_cs, compiled alongside both vertex entries
};

enum class PassStage : std::uint8_t {
    Shadow,      // in each cascade's depth pass after the scene's casters (PassContext::cascade)
    Opaque,      // in the HDR pass after the opaque surfaces, before the sky; depth test and write as the scene
    Transparent, // in the HDR pass after the transparent surfaces
    PostHdr,     // outside passes, on the anti-aliased HDR image before bloom and tone mapping
    Overlay,     // in the pass on the target after tone mapping (values as PassContext::output; ImGui comes after)
};

// What a game pass gets. The frame uniforms are in uniform slot 0 of both stages when the callback starts (a shader
// reads them through quench/Frame.hlsli); the renderer pushes them again afterwards, so a callback may use slot 0.
struct PassContext {
    gpu::CommandBuffer& commands;
    gpu::RenderPass* pass; // the open pass; null in PostHdr
    const shader::FrameUniforms& frame;
    // Shadow: none. Opaque, Transparent: the HDR target. PostHdr: the HDR image to read or to draw onto with
    // LoadOp::Load. Overlay: the target.
    gpu::TextureRef color;
    // The scene depth (reversed: near 1, far 0). Shadow: the cascade's layer of the shadow map (standard depth).
    // Sampled in PostHdr and Overlay where gpu::TextureUsage::Sampled is set in its desc. Empty in PostHdr with
    // Upscaling::Spatial or Temporal (the image is at the target's size, the depth is not).
    gpu::TextureRef depth;
    gpu::TextureFormat colorFormat = gpu::TextureFormat::Invalid; // pipeline formats of `pass`
    gpu::TextureFormat depthFormat = gpu::TextureFormat::Invalid;
    std::uint32_t width = 0; // pixels of `color` (Shadow: of the shadow map)
    std::uint32_t height = 0;
    int cascade = -1; // Shadow: the cascade being drawn
    // Overlay: what the target's values mean. SDR: display values (sRGB-encoded, or linear for sRGB formats). HDR
    // extended linear: linear values, paper white at output.paperWhite.
    gpu::DisplayOutput output{};
    // PostHdr: the scene depth at the size it was drawn at, also where `depth` is empty because an upscaler came in
    // between. Read it by uv, not by pixel. Empty with the path tracer and where the depth cannot be sampled.
    gpu::TextureRef renderDepth{};
};

using PassFn = std::function<void(PassContext& context)>;

// The camera of a frame. The projection is perspective with reversed depth and no far plane.
struct View {
    glm::mat4 view{1.0f};   // world -> view (right-handed, looking down -z; glm::lookAt)
    float fovY = 1.0f;      // vertical field of view (radians)
    float nearPlane = 0.1f; // m
    // A camera cut: no motion from the previous frame; the TAA history, the jitter and the noise sequences restart.
    bool cut = false;
    double time = 0.0; // seconds, for animated surfaces (FrameUniforms::cameraPos.w)
    // The center of the probe grid (every IndirectLight that has one); unset: the camera. A camera high
    // above the ground (top-down, strategy) sets the point it looks at, so the grid covers the ground.
    std::optional<glm::vec3> probeCenter{};
    // Rigid local-to-world transform of a moving interior. The screen gather reprojects nearby surfaces in
    // this frame, and the hybrid grid follows the same origin and axes. Set cut on a change of vehicle.
    // Unset for a stationary world. ProbeCenter is always specified in world coordinates.
    std::optional<glm::mat4> indirectFrame{};
};

struct RenderStats {
    float textureAnisotropy = 1.0f;    // of the materials' textures in this frame (1: none)
    float textureMipBias = 0.0f;       // with the upscaler's share; 0 without gpu::Caps::samplerLodBias
    std::uint32_t instances = 0;       // instances drawn in the HDR pass
    std::uint32_t culled = 0;          // visible instances outside the view
    std::uint32_t draws = 0;           // draw calls of scene surfaces in the HDR pass
    std::uint32_t shadowInstances = 0; // instances drawn into the cascades' depth (summed over cascades)
    std::uint32_t shadowDraws = 0;
    std::uint32_t occluded = 0;               // in the frustum, completely behind a wall
    std::uint32_t sharedSurfaceVertices = 0;  // animated once for multiple raster passes
    std::uint32_t shadowProxies = 0;          // per instance and cascade
    std::uint32_t cachedShadowInstances = 0;  // static casters skipped across the cascades
    std::uint32_t gpuClusters = 0;            // groups submitted to compute (no visibility readback)
    std::uint64_t clusterTrianglesCulled = 0; // triangles skipped across passes
    // Resident cluster LOD, counted once per camera frame. Simplified away = input - culled - drawn.
    std::uint64_t clusterLodInput = 0, clusterLodCulled = 0, clusterLodDrawn = 0;
    std::uint32_t clusterLodProxies = 0, clusterLodDraws = 0;
    std::uint32_t clusterResidentBytes = 0, clusterGeometryUploadBytes = 0; // native tree and index arena
    std::uint64_t clusterWorkspaceBytes = 0, clusterWorkspaceLimit = 0;
    std::uint32_t clusterPageEvictions = 0;
    std::uint32_t clusterVisibilityBytes = 0, clusterVisibilityDraws = 0;
    bool clusterMemoryLimited = false;
    bool clusterCutReused = false;     // unchanged unoccluded draw arguments and packed indices
    bool clusterDepthBypassed = false; // adaptive cooldown
    float clusterDepthSavings = -1.f;  // sampled fraction of list triangles removed, negative before first result
    bool clusterPagesGpu = false, clusterPagesHiZ = false, clusterPagesRead = false;
    std::uint32_t clusterPageRequests = 0, clusterPagesHidden = 0, clusterPageFeedbackBytes = 0;
    bool clusterDepthTemporal = false, clusterDepthReused = false; // capture path and actual prior-frame read
    std::uint32_t clusterLodLists = 0, clusterLodCommands = 0, clusterDepthLevels = 0, clusterDepthDraws = 0;
    std::uint32_t clusterLodDispatches = 0, clusterLodShared = 0;
    std::uint32_t clusterLodBudgetBytes = 0, clusterLodReservedBytes = 0;
    std::uint64_t clusterLodSharedInput = 0;  // GPU input compacted from CPU-matched spans
    std::uint64_t clusterLodHiZCulled = 0;    // CPU and audited GPU triangles
    std::uint32_t clusterLodGpuDraws = 0;     // included in clusterLodDraws
    std::uint64_t clusterLodGpuInput = 0;     // GPU triangles excluded from input/culled/drawn unless auditing
    std::uint64_t shadowTriangles = 0;        // submitted to the sun depth maps
    bool plantPass = false;                   // plants and cut-outs drawn after the solids in a pass of their own
    std::uint32_t transmittanceInstances = 0; // translucent casters drawn into the transmittance maps (summed)
    std::uint32_t transmittanceDraws = 0;
    std::uint32_t movedInstances = 0; // instances drawn into the motion vectors
    std::uint32_t lights = 0;         // local lights used this frame (at most 64)
    std::uint32_t areaLights = 0;     // of them, area lights (at most 8)
    // Lights per screen tile, summed over the 240 tiles (RenderSettings::lightTiles): lights * 240 when every
    // pixel shades every light, less the fewer tiles each light reaches.
    std::uint32_t lightTileRefs = 0;
    std::uint32_t lampImages = 0; // of `lights`, the lamps whose image shows beyond their range this frame
    // Lights with ray-traced shadows (RenderSettings::localLightShadows) that took a channel another light, or none,
    // had in the previous frame: the channel's history was another light's shadow.
    std::uint32_t localShadowChanges = 0;
    // Local lights with shadow maps (RenderSettings::localShadowMapSize), the maps rendered (a spot light's one, a
    // point light's six, an area light's five or six), the instances drawn into them (summed over the maps) and their
    // draw calls.
    std::uint32_t localShadowLights = 0;
    std::uint32_t localShadowMaps = 0;
    std::uint32_t localShadowInstances = 0;
    std::uint32_t localShadowDraws = 0;
    // Screen-space effects this frame: GTAO ran (AmbientOcclusion::ScreenSpace or the fallback); the screen-space
    // reflections ran (Reflections::ScreenSpace or the fallback; not in a frame without the previous one's image:
    // the first, after a cut or a resize); the draw calls of their own depth prepass (0 where the ray tracing
    // prepass gave the depth).
    bool screenOcclusion = false;
    bool screenReflections = false;
    bool screenIndirect = false; // a diffuse gather with previous radiance this frame (false after a cut)
    std::uint32_t screenPrepassDraws = 0;
    std::uint32_t renderWidth = 0; // the 3D resolution
    std::uint32_t renderHeight = 0;
    std::uint32_t pipelines = 0;        // pipelines created so far
    std::uint32_t skinnedInstances = 0; // skinned instances posed on the GPU this frame (drawn in view or shadows)
    std::uint32_t skinnedVertices = 0;
    // Of skinnedInstances, those whose palette did not change since the last frame: their skinned vertices are copied
    // from that frame's instead of skinned again.
    std::uint32_t skinnedReused = 0;
    // GPU time of the latest skinning pass whose time is known (palette upload and compute, a few frames old);
    // -1: none yet, or no GPU timing on this device (gpu::Caps::gpuTiming).
    float skinningGpuMs = -1.0f;
    // Ray tracing: instances in the top level, bottom levels built and refitted this frame.
    std::uint32_t rayInstances = 0;
    std::uint32_t rayBuilds = 0;
    std::uint32_t rayRefits = 0;
    std::uint32_t rayCompactions = 0; // bottom levels compacted this frame
    bool rayTopRefit = false;         // the top level was refitted this frame (same instances), not built
    // GPU memory of the ray tracing data: acceleration structures, the vertex and index tables, the hit texture
    // arrays and the probe atlases (not the targets). Also in a frame that traces nothing: what is still held.
    std::uint64_t rayMemoryBytes = 0;
    std::uint32_t hitTextures = 0; // material textures in the hit texture arrays
    // What this frame's hits wanted in the array of colors and in that of roughness, metal and relief: above
    // RenderSettings::rayHitTextures some have their material's values only.
    std::uint32_t hitColorTexturesWanted = 0;
    std::uint32_t hitDataTexturesWanted = 0;
    // Instances in the top level whose hits run their surface's function (SurfaceDesc::rayHit) this frame.
    std::uint32_t rayHitSurfaces = 0;
    std::uint32_t probes =
        0; // probes traced this frame, in every cascade (IndirectLight::Probes, RayTraced, Hybrid and Gather)
    std::uint32_t gatherRays = 0; // rays of the screen's probes this frame at most (IndirectLight::Gather)
    bool depthReused = false;     // the main pass started from the depth of the prepass
    // Traced light was asked for, but no surface lies within its range (indirectRange, reflectionRange).
    bool raysIdle = false;
    std::uint32_t pathSamples = 0; // samples in the path tracer's mean
    // The clouds drawn this frame (Off: none, or no weather on the scene), the size of the volumetric march, how
    // overcast it is around the camera (the weather's mean coverage within 6 km, 0..1: the sky's ambient light moves
    // toward the overcast's) and the faces of the sky cube drawn (without clouds: all six when the sky has changed).
    Clouds clouds = Clouds::Off;
    std::uint32_t cloudWidth = 0;
    std::uint32_t cloudHeight = 0;
    float cloudCover = 0.0f;
    std::uint32_t skyCubeFaces = 0;
    // The clouds were also drawn over the scene's surfaces this frame (a camera or surfaces at the cloud base or
    // higher: a mountain in its clouds, the ground under a camera above them), in a pass between the opaque surfaces
    // with the sky, the water and what lies on them (MaterialDesc::onSurface) and the other transparent ones.
    bool cloudsOverScene = false;
    // The lightning's light this frame (RenderSettings::lightning): the flashes' sum at the camera, each by its
    // distance (0: none; about 1.3 at the peak of a bright flash within a kilometre), and the flashes lit.
    float lightning = 0.0f;
    std::uint32_t lightningFlashes = 0;
    // The rain drawn this frame (Off: none, or no weather), the rain at the camera (the precipitation there less its
    // snow), the streaks and splashes drawn (none where no rain falls near the camera; where some does every instance
    // runs and most are empty), the casters drawn
    // into the occlusion map (with rain or snow), whether the shafts (and the rainbow) were drawn, and how much of the
    // sky above the camera is covered (0 open .. 1 under a roof: the occlusion map around the camera, read back a few
    // frames late; -1 before the first reading or without rain and snow): what weather audio takes for its roof
    // layer (audio::WeatherSoundState::cover).
    Rain rain = Rain::Off;
    float rainAtCamera = 0.0f;
    std::uint32_t rainStreaks = 0;
    std::uint32_t rainSplashes = 0;
    std::uint32_t rainOccluders = 0;
    bool rainShafts = false;
    bool rainbow = false;
    float rainCover = -1.0f;
    // The snow drawn this frame (Off: none, or no weather), the snowfall at the camera (the precipitation there times
    // its snow share), its share and the flakes drawn (none where no snow falls near the camera; where some does every
    // instance runs and most are empty where little falls);
    // the snowfall and its share are 0 while the snow is not drawn, as the rain at the camera is without rain.
    Snow snow = Snow::Off;
    float snowAtCamera = 0.0f;
    float snowShareAtCamera = 0.0f;
    std::uint32_t snowFlakes = 0;
    // Particles this frame: the systems drawn (visible, with live particles), their live particles and their slots
    // (every slot of a drawn system runs the vertex shader), the particles spawned, the trails drawn and their strips'
    // vertices.
    std::uint32_t particleSystems = 0;
    std::uint32_t pausedParticleSystems = 0;
    std::uint32_t particles = 0;
    std::uint32_t particleSlots = 0;
    std::uint32_t particleSpawns = 0;
    std::uint32_t trails = 0;
    std::uint32_t trailVertices = 0;
    // The water drawn this frame (Off: none, or the scene has none), whether its waves were evaluated on the GPU, the
    // modes per side of their cascades, the rings and triangles of its surface, the significant height of its
    // waves (m), and the frame's point and spot lights, which light it where they reach (`lights` counts them too).
    Water water = Water::Off;
    bool waterCompute = false;
    std::uint32_t waterModes = 0;
    std::uint32_t waterRings = 0;
    std::uint32_t waterTriangles = 0;
    float waterHeight = 0.0f;
    std::uint32_t waterLights = 0;
    // The water's bed map: the instances marked as the water's bed (InstanceDesc::waterBed), the layers the surface
    // read this frame, and the layers drawn again in it (the camera moved on, or the bed changed). How high over
    // its level the water runs up a shore in its washes (m; 0 without a bed map). The steps of the scene's
    // reflection in the water (0: the sky's only) and whether caustics were drawn.
    std::uint32_t waterBedInstances = 0;
    std::uint32_t waterBedLayers = 0;
    std::uint32_t waterBedDraws = 0;
    float waterWash = 0.0f;
    std::uint32_t waterReflectionSteps = 0;
    bool waterReflectionsTraced = false; // The displaced surface reflection pass ran this frame.
    bool waterCaustics = false;
    // The floor of a water with an end was traced this frame (WaterRefraction::RayTraced).
    bool waterFloorTraced = false;
    // The sun's glare was drawn this frame (RenderSettings::sunGlare): the sun is in the picture or close to it.
    bool sunGlare = false;
    // The displaced surface received ray-traced sun shadows this frame.
    bool waterSunTraced = false;
    // The bodies that wrote into the wake map this frame, the steps the map was simulated by, and whether the surface
    // read it or the tracks kept around it (they are left out again some time after the last body stopped).
    std::uint32_t waterWakes = 0;
    std::uint32_t waterWakeSteps = 0;
    std::uint32_t waterStrikes = 0; // blows that went into the map this frame (Scene::strikeWater)
    bool waterWakeMap = false;
    bool waterSurf = false;            // the sea was drawn with surf on steep shores (Scene::setWaterSurf)
    std::uint32_t waterBursts = 0;     // blows whose water was in view (Scene::burstWater)
    std::uint32_t waterBurstDrops = 0; // and the drops drawn of them
    std::uint32_t waterShelter = 0;    // squares of the sea's shelter that it was drawn with (Scene::setWaterShelter)
    // What the sea sees behind (RenderSettings::waterNearReach; 0: one image).
    std::uint32_t waterNearInstances = 0;
    bool waterUnder = false; // the lens could reach the water, so the underwater pass ran
};

class Renderer {
public:
    // The engine's pipelines are created here; surface pipelines when a surface is first drawn with a blend mode.
    static Result<Renderer> create(gpu::Device& device, const RenderSettings& settings = {});

    Renderer(Renderer&& other) noexcept;
    Renderer& operator=(Renderer&& other) noexcept;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer();

    void setSettings(const RenderSettings& settings);
    const RenderSettings& settings() const;
    const ActiveEffects& effects() const;
    // What fell back from the settings and why, one line each ("ray-traced shadows: the device has no ray tracing
    // (gpu::Caps::rayTracing); shadow maps"), as the warnings logged when the effects were chosen; empty when every
    // effect runs as set.
    std::span<const std::string> fallbacks() const;

    // Creates the opaque pipeline at once, so a shader that does not fit the surface interface fails here.
    Result<SurfaceId> addSurface(const SurfaceDesc& desc);

    // Callbacks run in the order they were added within a stage, every frame until removed.
    PassId addPass(PassStage stage, std::string name, PassFn fn);
    void removePass(PassId pass);

    // Records the frame into `commands`: the scene seen from `view`, tone mapped into `target` (a color target of any
    // size; sRGB and UNORM formats both get display values). One render per scene and frame: the scene's motion
    // vectors are measured from its previous render. With an HdrExtendedLinear output (an Rgba16Float target, as the
    // swapchain of that composition) the HDR curve maps highlights up to output.headroom (ToneMap.h); other outputs
    // get the SDR curve (Hdr10 is not supported: SDR values, logged once).
    void render(Scene& scene, const View& view, gpu::CommandBuffer& commands, const gpu::TextureRef& target,
                const gpu::DisplayOutput& output = {});

    const RenderStats& stats() const;
    // Diagnostic only. After submitting the frame, synchronously count the triangles
    // its native opaque lists drew (including rigid objects without a LOD tree).
    Result<std::uint64_t> downloadListTriangles() const;
    gpu::TextureFormat hdrFormat() const;    // color format of the HDR pass (Opaque, Transparent, PostHdr)
    gpu::TextureFormat depthFormat() const;  // depth format of the HDR pass
    gpu::TextureFormat shadowFormat() const; // depth format of the shadow passes

private:
    Renderer() = default;
    std::unique_ptr<detail::RendererImpl> m_impl;
};

} // namespace quench::render
