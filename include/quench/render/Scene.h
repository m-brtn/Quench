#pragma once

// The retained scene of the render module: meshes, textures, materials, instances and lights are registered once and
// referenced by plain handles; a frame only updates what changed (transforms, visibility). render::Renderer draws a
// Scene from a camera. The registered data is what later backends need as well (ray tracing builds its acceleration
// structures from the meshes and instances).
//
// Units: meters, linear HDR colors. Light values follow the shading of quench/Surface.hlsli: a directional light's
// color times intensity is the irradiance on a surface facing it (a white diffuse surface reflects 1 / pi of it), a
// point or spot light's is the irradiance at 1 m, an area light's is the radiance of its surface (as
// MaterialDesc::emissive: the camera sees its shape so); ambient values are the radiance of a uniform surround (a white
// surface reflects all of it).

#include <quench/assets/Texture.h>
#include <quench/core/Result.h>
#include <quench/particles/Particles.h>
#include <quench/particles/Trail.h>
#include <quench/render/Handles.h>
#include <quench/water/Surf.h>
#include <quench/water/Water.h>
#include <quench/weather/Weather.h>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace quench::gpu {
class Device;
}

namespace quench::render {

class Renderer;

namespace detail {
struct SceneImpl;
struct ClusterTree;
} // namespace detail

// The engine's vertex (64 bytes, the layout of assets::ModelVertex), read by surface shaders as QuenchVertexIn
// (quench/Surface.hlsli).
struct Vertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
    glm::vec4 color{1.0f}; // linear; multiplied with InstanceDesc::color and the material's base color
    // For normal maps. xyz: unit tangent along +u; w: +-1, the bitangent (toward -v, the normal map's +y as in glTF)
    // is w * cross(normal, tangent). MikkTSpace tangents from quench_cook or computeTangents (MeshBuilder.h).
    glm::vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f};
};
static_assert(sizeof(Vertex) == 64);

// The joints that move one vertex of a skinned mesh (the layout of assets::ModelSkinVertex): indices into the mesh's
// joints and their weights in 1/65535 (normalized to their sum when skinned).
struct SkinVertex {
    std::array<std::uint16_t, 4> joints{};
    std::array<std::uint16_t, 4> weights{65535, 0, 0, 0};
};
static_assert(sizeof(SkinVertex) == 16);

// One vertex's offsets in a blend shape (morph target; the layout of assets::ModelMorphVertex).
struct MorphVertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f};
    glm::vec3 tangent{0.0f};
};
static_assert(sizeof(MorphVertex) == 36);

struct MeshDesc {
    std::span<const Vertex> vertices;
    std::span<const std::uint32_t> indices; // triangle list, counter-clockwise front faces
    std::string_view name{};                // debug name for GPU captures
    // A skinned mesh: one entry per vertex (vertices in the bind pose) and the number of joints its instances get
    // matrices for (Scene::setJointPalette). Empty: a rigid mesh.
    std::span<const SkinVertex> skin{};
    std::uint32_t jointCount = 0;
    // Blend shapes: morphTargetCount targets of one offset per vertex each, the first target's first
    // (morphs.size() == morphTargetCount * vertices.size()). Their instances get weights (Scene::setMorphWeights);
    // the renderer adds the weighted offsets to the vertices on the GPU before skinning, in the same pass.
    std::span<const MorphVertex> morphs{};
    std::uint32_t morphTargetCount = 0;
    // Optional contiguous triangle groups for large, spatially ordered static meshes. 0 disables.
    std::uint32_t clusterTriangles = 0;
    bool computeDeformation = false; // allow surface_deform_cs to read these vertices
    bool clusterLod = false; // build a resident hierarchy for rigid opaque geometry (clusterTriangles takes priority)
};

// A solid, opaque parallelogram in world space (centre +/- each half axis).
// Keep it inside an actual opaque wall. Split it around doors and windows.
struct Occluder {
    glm::vec3 center{}, halfU{}, halfV{};
};

// RGBA8 pixel data, rows tightly packed, top row first.
struct TextureData {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::span<const std::byte> pixels;
    bool srgb = true;    // color (base color, emissive); false for data (metallic-roughness, masks)
    bool mipmaps = true; // generated on the GPU
    std::string_view name{};
};

enum class BlendMode : std::uint8_t {
    Opaque,     // depth write, drawn front to back by material
    AlphaBlend, // straight alpha (MaterialDesc::baseColor.a, the surface's opacity), drawn back to front
    Additive,   // color added, drawn back to front
};

// How a material casts the sun's shadows. Cut-out holes (MaterialDesc::alphaCutoff) let the light through in every
// mode that casts.
enum class ShadowMode : std::uint8_t {
    Auto,        // by the blend mode: Opaque is Solid, AlphaBlend Translucent, Additive (light) casts none
    None,        // no shadows
    Solid,       // blocks the light
    Translucent, // lets the light through by the surface's opacity, tinted by its hue
                 // (RenderSettings::translucentShadows)
};

struct MaterialDesc {
    SurfaceId surface{};       // Renderer::addSurface of the renderer that draws the scene; null: the standard surface
    glm::vec4 baseColor{1.0f}; // linear rgb, a: opacity
    glm::vec3 emissive{0.0f};  // linear radiance, added after lighting (bloom picks up values above about 1.6)
    float roughness = 0.5f;    // perceptual, 0..1
    float metallic = 0.0f;     // 0..1
    float alphaCutoff = 0.0f;  // > 0: pixels with a lower opacity are discarded, in the shadows too
    BlendMode blend = BlendMode::Opaque;
    bool doubleSided = false; // no back-face culling; back faces are shaded with the flipped normal
    ShadowMode shadows = ShadowMode::Auto;
    // The standard surface reads 0: base color (sRGB), 1: metallic-roughness (green: roughness, blue: metallic, as
    // in glTF), 2: normal map (linear, tangent space as in glTF; needs the vertex tangents), 3: emissive (sRGB,
    // multiplied with `emissive`). A custom surface reads them as quenchTexture0..3. Unset slots sample white.
    std::array<TextureId, 4> textures{};
    std::array<glm::vec4, 4> params{}; // MaterialUniforms::params, for custom surfaces
    std::string_view name{};
    // Anisotropic GGX (the standard surface, ray hits and the path tracer; KHR_materials_anisotropy's model): 0
    // isotropic, up to 1 where the roughness along the direction is 1 (brushed metal). The direction is the vertex
    // tangent (+u) turned by anisotropyRotation (radians) toward the bitangent; needs vertex tangents.
    float anisotropy = 0.0f;
    float anisotropyRotation = 0.0f;
    // The rain on it (RenderSettings::rain; docs/weather.md, "Wetness and puddles"), where the rain reaches it: how
    // wet it gets as the weather's ground does (0: never, 1: as open ground; darker and glossier), how much standing
    // water collects in the hollows of its up-facing parts (0: none, 1: puddles over about a third of it when the
    // weather's hollows are full), and whether it is water (a lake: only the rings of the rain's drops). Surface
    // shaders get them through quench/Surface.hlsli (MaterialUniforms::weather).
    float wetness = 1.0f;
    float puddles = 0.0f;
    bool water = false;
    // The snow on it (RenderSettings::snow; docs/weather.md, "Snow"), where the snow reaches it: how much of the
    // weather's snow cover lies on its up-facing parts (0: none, a surface that is warm or moves; 1: as on open
    // ground). Water takes none.
    float snow = 1.0f;
    // A clear layer over the material, with reflections of its own (docs/render.md, "Clear coat"): the lacquer of a
    // painted hull or car body, the polished faces of a pane of glass. clearCoat is its share (0: none, 1: all of
    // the surface), clearCoatRoughness how sharp its image is, clearCoatReflectance what it reflects seen straight on
    // (0.04: a lacquer; 0.08: a pane with two faces). The material shows through it, dimmed by what the layer
    // reflects. On an alpha-blended material the opacity thins the material, not the layer's image. Traced and
    // screen-space reflections follow the layer's roughness; ray hits and the path tracer leave the layer out.
    float clearCoat = 0.0f;
    float clearCoatRoughness = 0.05f;
    float clearCoatReflectance = 0.04f;
    // On a coated AlphaBlend pane the clear part absorbs light without reflecting it diffusely.
    // Give its opacity (0 disables this, 1 is reserved for opaque ink). Greater alpha values
    // cover the glass with the diffuse material. Raster lighting only, in steps of 1/255.
    float paneOpacity = 0.0f;
    // Custom raster surfaces only. Reserve texture 3 and params[3] for the open sea's short-wave
    // slopes when caustics are enabled (docs/water.md). Leave texture 3 unset and emissive zero.
    bool waterSlopes = false;
    // The light that the open sea's waves throw back at what stands over them: the moving net on a hull, a quay or a
    // bridge's underside (docs/water.md, "The light the waves throw back"; RenderSettings::waterCaustics). Reserves
    // texture 3 and params[3]: leave the texture unset; not together with waterSlopes or an emissive colour.
    bool waterLight = false;
    // An alpha-blended material fades over this distance (m along the view) in front of what stands behind it, the
    // scene's water included, so that a veil of spray or mist meets it without a cut line (docs/render.md, "Soft
    // edges"). 0: none. The standard surface does it by itself, a custom one with QUENCH_SURFACE_SOFT or with its own
    // use of quenchClearance (quench/Surface.hlsli). A frame that shows such a material copies its depth once.
    float softness = 0.0f;
    // A blended material that lies on an opaque surface or on the water, such as a mark, a stain, foam or a baked
    // shade. It is drawn before the other blended ones and before the clouds in front of the scene
    // (RenderSettings::cloudsOverScene), which cover it as they cover what it lies on. Other blended materials are
    // thinned by the clouds in front of them, by their own distance: right for what stands free, but a dark mark on the
    // ground would show too strongly through a thin cloud.
    bool onSurface = false;
};

// How a skinned mesh's vertices follow their joints. Linear blends the joints' matrices: cheap and exact for one joint,
// but a vertex between two joints twisted against each other moves toward the bone (a joint twisted by 180 degrees
// collapses to a line, the "candy wrapper"). Dual quaternion blends rigid motions: the limb keeps its thickness under
// twists and bends, and joints bulge slightly where they bend. Dual quaternions take a joint's rotation, translation
// and uniform scale (the cube root of its matrix's determinant, blended linearly); a non-uniform scale or a shear in
// a palette is lost.
enum class Skinning : std::uint8_t { Linear, DualQuaternion };

struct InstanceDesc {
    MeshId mesh{};
    MaterialId material{};
    glm::mat4 transform{1.0f}; // object -> world
    glm::vec4 color{1.0f};     // multiplies the vertex color (the standard surface: also the base color)
    glm::vec4 custom{0.0f};    // passed to the surface shader as QuenchSurfaceInput::custom
    bool visible = true;
    bool castsShadows = true;             // as the material's ShadowMode says; false: none
    Skinning skinning = Skinning::Linear; // for skinned meshes
    // The instance is ground under the scene's water (a seabed, an island, a shore): the water's bed map holds the
    // water's depth over it, where the waves fade and the surf's foam lies (docs/water.md, "Shores"). The highest
    // such surface at a place counts; one over the water (a pier, a boat) is not the water's bed.
    bool waterBed = false;
    // false: rays never meet the instance, and its mesh takes no memory for them (acceleration structures, copies of
    // its vertices and indices, hit textures) unless another instance of the mesh is in them. The rasterizer draws it
    // as before, also into shadow maps. For what rays cannot meet as it is drawn, such as quads that a vertex shader
    // spreads out of points of the mesh. Missing from ray-traced shadows, occlusion, light and reflections and from the
    // path tracer's image.
    bool rayTraced = true;
};

// A body that moves through the scene's water and leaves a wake (Scene::addWake; docs/water.md, "Wakes"): the part of
// it in the water, as an ellipse along its heading.
struct WakeDesc {
    float halfLength = 2.0f; // m, along the heading
    float halfWidth = 0.8f;  // m
    float draft = 0.25f;     // how deep the keel lies in the water (m): the water it moves, the height of its waves
    float foam = 1.0f;       // how much foam it churns up at speed (0: none)
    // 0..1: spray swept off the chines of a fast hull and a spreading propeller wash. Scales in as the hull climbs out
    // of the water: from a speed of 0.45 sqrt(9.81 x its length), whole at 1.
    float planing = 0.0f;
};

// Optional jets sharing a hull's wake map stamp. For one screw use port alone.
struct WakePropellers {
    glm::vec2 port{0.0f}, starboard{0.0f}; // jet origins (world xz, m)
    glm::vec2 direction{0.0f};             // flow direction (world xz, normalized where used), forward in reverse
    glm::vec2 thrust{0.0f};                // port and starboard loads (0..1), including immersion
    float radius = 0.0f;                   // m at emergence, 0 for the generic stern wash
    // A positive run starts each jet underwater at its rotor and places the surface boil downstream.
    glm::vec2 rotorY{0.0f}; // port and starboard world heights (m)
    float run = 0.0f;       // horizontal distance to the surface boil (m)
    float lift = 1.0f;      // 0..1: how much of the boil stands over the sea. 0: only its foam, under a jet that a game
                            // draws as a body of its own
    float foam = 1.0f; // how white the wash is: 1: a screw deep under a hull, 2 to 4: a pump's jet that strikes the
                       // sea, or a small screw that blows its engine's exhaust out behind a slow boat
};

// The lower edge of a planing hull's transom (Scene::setWakeTransom). At speed the water leaves it and closes some
// metres astern: a hollow with a clear sheet of water, veiled by the bubbles from the hull's bottom, and froth as fine
// as sand around the wash of its drives. The bottom is taken as a V: deepest in the middle, at the sea's level at the
// ends of the edge.
struct WakeTransom {
    glm::vec2 edge{0.0f};   // its middle (world xz, m)
    float halfWidth = 0.0f; // m
    float depth = 0.0f;     // how far the middle lies under the sea around the hull (m), 0: no hollow
};

// Something that strikes the water once (Scene::strikeWater): a hull that lands after a jump, what falls into the sea.
// The water gives way in an ellipse and stands up around it, and the ring runs out as waves of its own.
struct WaterStrike {
    glm::vec2 position{0.0f};    // its middle (world xz, m)
    glm::vec2 along{1.0f, 0.0f}; // the way its long axis points
    float halfLength = 1.0f;     // m, along it
    float halfWidth = 1.0f;      // m, across it. The ring stands up to twice as far out
    float depth = 0.3f;          // about how deep the water gives way (m), 0: only foam
    float foam = 0.6f;           // the share of the ellipse left white (0..1), torn towards its rim
    float rise = 0.35f;          // s in which the white water comes up, from the middle outwards. 0: at once
};

// Water that a blow throws into the air (Scene::burstWater): a crest against a rock or a wall, a hull that lands beside
// one. It springs from a line on the water as a sheet of clumps, rises, tears and falls back, and the wind takes its
// mist. Its looks follow from these numbers and its age alone.
struct WaterBurst {
    glm::vec3 position{0.0f};        // the middle of the line (world, m), on the water
    glm::vec2 out{1.0f, 0.0f};       // world xz, across the line: away from what was struck
    glm::vec3 way{0.0f, 1.0f, 0.0f}; // where the middle of the water flies
    float halfLength = 2.0f;         // m of the line, to each side of its middle
    float speed = 6.0f;              // m/s of the fastest water: it rises about speed² / 2 g
    float volume = 1.0f;             // m³ in all
    float spread = 0.42f;            // rad: how far the water flies to either side of `way`, across the line
    double time = -1.0;              // View::time of the blow. Negative: that of the next frame
    std::uint32_t seed = 0;          // another number, another shape
};

// Rect, Disk and Tube are area lights: an emitting rectangle, disk or cylinder (a light strip, a neon tube).
enum class LightType : std::uint8_t { Directional, Point, Spot, Rect, Disk, Tube };

// The first directional light is the sun: it lights the scene with cascaded shadow maps (when castsShadows and the
// renderer has cascades) and places the sun in the sky. Further directional lights, point, spot and area lights light
// the surfaces; per frame the renderer uses at most 64 of them, the nearest to the camera, of which at most 8 area
// lights, and a surface shades those that reach its part of the screen (RenderSettings::lightTiles); ray hits and the
// path tracer use the nearest 16. Local lights have shadows where they are ray traced
// (RenderSettings::localLightShadows: the nearest ones with castsShadows; area lights soft by their area) and, without
// ray tracing, from shadow maps where RenderSettings::localShadowMapSize asks for them. A light with zero color or
// intensity is off (a sun that is off still places the sun disc and casts no shadows).
//
// Area lights are shaded with linearly transformed cosines (diffuse and specular, docs/render.md, "Area lights").
// The scene draws their shape with the light's radiance (an instance, a material and a mesh of its own, not in the
// counts or handles of the scene); a one-sided shape shows it from its front only, and it casts no shadows.
struct LightDesc {
    LightType type = LightType::Point;
    glm::vec3 color{1.0f}; // linear
    float intensity = 1.0f;
    glm::vec3 position{0.0f};               // area lights: the center
    glm::vec3 direction{0.0f, -1.0f, 0.0f}; // the way the light shines (directional, spot; rect, disk: the normal)
    float range = 10.0f;      // local lights: the light fades to zero at this distance (m; area lights: from the shape)
    float innerAngle = 0.35f; // spot: half angle of the full-intensity cone (radians)
    float outerAngle = 0.5f;  // spot: half angle where the light ends
    bool castsShadows = true; // the sun; local lights with traced local light shadows or shadow maps
    float sourceRadius = 0.0f; // point, spot: the radius of the emitting sphere (m): soft traced shadows
    // Point, spot: how far the lamp's own image shows in smooth surfaces (m; 0: no farther than `range`). The light
    // still ends at `range`; beyond it only the highlight of the emitting sphere is drawn, on opaque surfaces with
    // a roughness below 0.3 (a streak on wet ground), with the light's shadows where it has any and the surface's
    // ambient occlusion. Reflection rays pass what is within twice `sourceRadius` of such a lamp, its glowing
    // shape, which they would show a second time (the nearest 32 such lamps of a frame).
    float highlightRange = 0.0f;
    // The radiance of the lamp's glowing surface as its mesh shows it (MaterialDesc::emissive): the image is the
    // reflection of a sphere of `sourceRadius` that glows so, which is what reflection rays would bring of the mesh
    // if enough of them found it. Negative (the default): what the light's intensity says of such a sphere,
    // color x intensity / (pi sourceRadius^2), which is far more than a lamp's mesh usually glows with: its image
    // then outshines the lamp. A lamp with an image shows in smooth surfaces as that image at any distance, in
    // place of the light's own highlight.
    glm::vec3 highlightRadiance{-1.0f};
    // Area lights (m): rect: width along `tangent` and height; disk: x the radius; tube: x the length along
    // `tangent`, y the radius.
    glm::vec2 size{1.0f, 1.0f};
    glm::vec3 tangent{1.0f, 0.0f, 0.0f}; // rect: the direction of its width; tube: its axis (unit, across direction)
    bool twoSided = false;               // rect, disk: light from both faces
};

// Sky, ambient light, fog and exposure. The defaults are a clear day with the sun about 25 degrees high
// (render::daylightFor() makes them for any sun elevation).
struct Environment {
    glm::vec3 skyZenith{0.17f, 0.42f, 1.10f};     // sky radiance overhead
    glm::vec3 skyHorizon{0.68f, 0.86f, 1.12f};    // sky radiance at the horizon
    glm::vec3 skyGround{0.25f, 0.27f, 0.30f};     // radiance below the horizon
    glm::vec3 sunGlow{2.6f, 2.4f, 2.1f};          // glow around the sun and haze toward it
    float atmosphere = 1.0f;                      // 0: the horizon-zenith gradient only, 1: single-scattering sky model
    glm::vec3 sunDisc{40.0f, 37.0f, 32.0f};       // radiance of the sun disc (0: no disc)
    float sunAngularRadius = 0.0175f;             // radians (stylized: the real sun has 0.0047)
    glm::vec3 skyAmbient{0.21f, 0.34f, 0.62f};    // ambient radiance from above
    glm::vec3 groundAmbient{0.18f, 0.15f, 0.11f}; // ambient radiance from below
    float fogDensity = 0.0f;                      // at fogBaseHeight (1/m); 0: no fog
    float fogFalloff = 0.08f;                     // density falls by e every 1 / falloff meters upward
    float fogBaseHeight = 0.0f;                   // m
    float fogMaxAmount = 1.0f;                    // 0..1
    float fogSunScatter = 0.6f;                   // 0..1: fog brightens toward the sun
    glm::vec3 fogColor{0.66f, 0.82f, 1.05f};      // fog radiance away from the sun
    // Moist air over a sea, a layer hundreds of metres deep: its long way toward the horizon scatters the light
    // many times and glows nearly white, a short way of it is a pale turquoise veil. A band of light on both sides of
    // the horizon in place of a hard line. The sky, the clouds, the water's reflection and every surface have it.
    float hazeDensity = 0.0f;                 // extinction of green light at fogBaseHeight (1/m; a fair day 4e-5)
    float hazeHeight = 900.0f;                // it thins by e every this many metres upward
    float hazeForward = 0.25f;                // 0..1: how much of its light is scattered on toward the camera
    glm::vec3 hazeColor{1.10f, 1.12f, 1.02f}; // radiance of a deep layer of it, across the sun's direction
    // The light that stays in the air around a sun at the horizon or below it, as radiance on the horizon under the sun
    // (0: none; about 1 at sunset, gone 9 degrees below it): orange along the horizon, gold over it and pale higher up,
    // on the far side a rose band over the earth's shadow. The gradient of skyHorizon and skyZenith then holds the
    // blue. High clouds go on catching the sun for minutes after it has set on the ground.
    glm::vec3 twilight{0.0f};
    float exposure = 1.0f;
    glm::vec2 whiteBalance{1.0f}; // linear red and blue camera gains relative to green, before tone mapping
    glm::vec3 shadowGain{1.0f};   // RGB gain at black, half strength at exposed middle grey
    float saturation = 1.0f;      // before tone mapping, 0 for greyscale
    float starIntensity = 0.f;    // sky only, 1 for a clear night, fade through twilight
    bool moonDisc = false;        // show a moon in the directional light's place, using sunDisc and sunAngularRadius
};

class Scene {
public:
    // Meshes and textures are uploaded through the device; the scene must not outlive it.
    // Opt into hardware-normalized vertex fetch for rigid scene geometry on native Metal.
    // Positions and UVs stay exact. Directions use SNORM16 and colours use half floats.
    explicit Scene(gpu::Device& device, bool compactVertices = false);
    bool compactVertices() const;
    Scene(Scene&& other) noexcept;
    Scene& operator=(Scene&& other) noexcept;
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    ~Scene();

    gpu::Device& device() const;

    // Uploads the vertices and indices (without waiting for the GPU). Bounds for culling are computed here.
    Result<MeshId> addMesh(const MeshDesc& desc);
    // Instances that use the mesh must be removed first.
    void removeMesh(MeshId mesh);
    // Weak link to a cheaper rigid mesh inside the original bounds. Use the same vertex conventions.
    // Switch when a cascade texel covers at least this much in object space. Null clears the link.
    void setShadowMesh(MeshId mesh, MeshId proxy, float texelSize);
    // Replaces the scene's world-space occluders. The game must remove them when opening or moving a wall.
    void setOccluders(std::span<const Occluder> walls);

    Result<TextureId> addTexture(const TextureData& data);
    // Pixel data with its mip levels (cooked KTX2 textures), in a format the device can sample.
    Result<TextureId> addTexture(const assets::TextureImage& image, std::string_view name = {});
    // A texture without pixels yet: materials sample it as white until setTexture() fills it (asset loading).
    TextureId addEmptyTexture();
    // New pixels (size and format may change) under the same handle; on an error the texture keeps its old ones.
    Result<void> setTexture(TextureId texture, const TextureData& data);
    Result<void> setTexture(TextureId texture, const assets::TextureImage& image, std::string_view name = {});
    // Materials that use the texture sample white afterwards.
    void removeTexture(TextureId texture);

    MaterialId addMaterial(const MaterialDesc& desc);
    void setMaterial(MaterialId material, const MaterialDesc& desc);
    // Instances that use the material must be removed or given another material first.
    void removeMaterial(MaterialId material);

    InstanceId addInstance(const InstanceDesc& desc);
    // The previous transform is kept for motion vectors (TAA); teleport: no motion from the old place (a respawn).
    void setTransform(InstanceId instance, const glm::mat4& transform, bool teleport = false);
    void setVisible(InstanceId instance, bool visible);
    // InstanceDesc::castsShadows: false takes the instance out of the shadow maps, the traced shadows and occlusion
    // and the rain's occluders (a shell around another instance, such as an inverted-hull outline, shadows it).
    void setCastsShadows(InstanceId instance, bool castsShadows);
    // InstanceDesc::waterBed.
    void setWaterBed(InstanceId instance, bool waterBed);
    void setInstanceMaterial(InstanceId instance, MaterialId material);
    void setInstanceColor(InstanceId instance, const glm::vec4& color, const glm::vec4& custom = glm::vec4(0.0f));
    // An instance of a skinned mesh: one matrix per joint of the mesh, each taking a bind-pose vertex to its posed
    // place in the mesh's space (the joint's model matrix times its inverse bind matrix, as
    // animation::AnimationSystem::skinPalette computes). Until the first call the instance shows the bind pose. The
    // renderer skins on the GPU (a compute pass), culls with bounds from the palette and measures motion vectors from
    // the previous palette, as setTransform does for the transform; teleport: no motion from the old pose.
    void setJointPalette(InstanceId instance, std::span<const glm::mat4> palette, bool teleport = false);
    void setSkinning(InstanceId instance, Skinning skinning);
    // The weights of the mesh's blend shapes, one per target (fewer: the rest 0); all 0 until the first call. A vertex
    // moves by the sum of its targets' offsets times their weights (any value, also negative or above 1); its normal
    // and tangent are the sums of theirs, normalized, the tangent made perpendicular to the normal. Targets at weight 0
    // are skipped: with every weight 0 the vertices are the mesh's own, bit for bit. The culling bounds grow by the
    // largest offsets times the weights; motion vectors follow the change from the previous weights.
    void setMorphWeights(InstanceId instance, std::span<const float> weights);
    void removeInstance(InstanceId instance);

    LightId addLight(const LightDesc& desc);
    void setLight(LightId light, const LightDesc& desc);
    void removeLight(LightId light);

    void setEnvironment(const Environment& environment);
    const Environment& environment() const;
    // The weather the renderer draws the clouds of (RenderSettings::clouds; docs/weather.md): a copy, so a game sets
    // it again after each Weather::update. Without one (the default, or after clearWeather) no clouds are drawn.
    void setWeather(const weather::Weather& weather);
    void clearWeather();
    const weather::Weather* weather() const; // null: none

    // The scene's water (RenderSettings::water; docs/water.md): a sea at a level, endless in x and z, with the waves
    // of its sea state at View::time. A change of the sea state makes its waves anew (some milliseconds): change it
    // in steps, not every frame. A game that asks where the surface is (buoyancy) makes its own water::Waves from
    // the same sea state and evaluates a water::Surface at the same time. Without one (the default, or after
    // clearWater) no water is drawn.
    void setWater(const water::WaterDesc& water);
    void clearWater();
    const water::WaterDesc* water() const; // null: none
    // What headlands, islands, breakwaters and quays leave of the sea around them (docs/water.md, "Shelter"): the
    // field of a water::Shelter, set again every frame after its update(), as the game's water::Surface takes it.
    // An empty one (the default) leaves the sea as it is and costs nothing. A water with an end has a lee of its own
    // and does not read it.
    void setWaterShelter(const water::ShelterField& shelter);
    const water::ShelterField& waterShelter() const;
    // Surf on steep shores (docs/water.md, "Surf on rocks and walls"; RenderSettings::waterSurf), from the first call
    // with a steep shore in reach. The waves then come up to rock, rubble and walls among the water's bed instances,
    // stand up at them and leave white water and wet stone. Every new blow of `surf` throws up its water (burstWater).
    // Call it every frame after its update(). Without a steep shore nothing is drawn another way and nothing costs, and
    // it ends by itself when none has been in reach for some seconds of the surface's time.
    void setWaterSurf(const water::Surf& surf);
    void clearWaterSurf();
    bool waterSurf() const;
    // One burst, whatever made it. Of more than 192 in the air the oldest are forgotten.
    void burstWater(const WaterBurst& burst);
    // Bodies share a 128 m square of waves and foam centred 32 m ahead of the camera by default.
    // For one moving planing hull nearby, the centre shifts up to 32 m astern of the hull.
    // A square of 768 m around it keeps their tracks: the foam and the pale water, without waves.
    // No wakes with RenderSettings::waterWakes off.
    // A game moves a wake every frame to where its body is: the middle of the body's part in the water (y is not
    // used), its heading (world xz; normalized where used) and its speed through the water (m/s; the foam follows
    // it). The renderer takes the 16 nearest the camera. A body at rest (slower than 0.05 m/s) with no propeller
    // thrust leaves the water alone. The waves run on for half a minute after the last source stops, the tracks for two
    // and a half.
    WakeId addWake(const WakeDesc& desc);
    void setWake(WakeId wake, const glm::vec3& position, const glm::vec2& forward, float speed);
    // Scale a planing hull's bow wave from 0 (clear of the water) to 1 (full contact, as in setWake).
    void setWakeWithBowContact(WakeId wake, const glm::vec3& position, const glm::vec2& forward, float speed,
                               float bowContact);
    // Port and starboard loads scale the fresh foam at each chine (0 dry, 1 nominal, up to 1.5 on impact).
    // Supply propellers every frame for independent stern crests. Other setters restore the generic wash.
    void setWakeWithLoads(WakeId wake, const glm::vec3& position, const glm::vec2& forward, float speed,
                          float bowContact, glm::vec2 chineLoads, const WakePropellers& propellers = {});
    // The hollow behind the transom of a hull at speed, in the drawn surface of the water. It stays with the wake
    // until the next call: move it with the hull, with a depth of 0 while the stern flies.
    void setWakeTransom(WakeId wake, const WakeTransom& transom);
    // How far the hollows lie under the sea at a place (world xz) now (m, 0 outside them): for what a game draws at
    // the water's surface. The physics of a game does not know them.
    float wakeHollow(const glm::vec2& at) const;
    void removeWake(WakeId wake);
    // One blow on the water, drawn into the wake map (RenderSettings::waterWakes) with the next frame that steps it. It
    // needs no wake. Of more than 8 that wait for a frame the oldest are forgotten.
    void strikeWater(const WaterStrike& strike);

    // Particle systems (docs/particles.md). A system spawns at its emitter's place (transform: the emitter's space to
    // world) as its desc says, and the renderer steps it every frame by View::time's change (at most 0.25 s; on the
    // GPU or the CPU, RenderSettings::particles) and draws it after TAA and upscaling. Its particles take
    // desc.maxParticles of the scene's slots (at most particles::kMaxSceneParticles together): an error when they
    // would be exceeded.
    Result<ParticleSystemId> addParticles(const particles::ParticleDesc& desc,
                                          const glm::mat4& transform = glm::mat4(1.0f));
    // A new desc; another maxParticles restarts the system (an error when the slots would be exceeded: it keeps its
    // old desc).
    Result<void> setParticles(ParticleSystemId system, const particles::ParticleDesc& desc);
    // Spawns between frames are placed along the motion from the last frame's transform; teleport: a jump.
    void setParticleTransform(ParticleSystemId system, const glm::mat4& transform, bool teleport = false);
    // Off: no spawns by rate or distance; its live particles go on.
    void setParticlesEmitting(ParticleSystemId system, bool emitting);
    // Hidden: neither drawn nor stepped (its particles wait where they are).
    void setParticlesVisible(ParticleSystemId system, bool visible);
    // Decorative systems only. Enclose all live particles in world space. Outside the padded view,
    // pause the simulation and discard new spawns. A nonpositive radius disables this policy.
    void setParticleSimulationBounds(ParticleSystemId system, glm::vec3 center, float radius);
    void burstParticles(ParticleSystemId system, std::uint32_t count);
    // One particle at each world position at the next frame, with `velocity` plus the desc's start velocity.
    void emitParticles(ParticleSystemId system, std::span<const glm::vec3> positions,
                       const glm::vec3& velocity = glm::vec3(0.0f));
    void restartParticles(ParticleSystemId system); // forgets its particles
    void removeParticles(ParticleSystemId system);  // trails that shed sparkles into it stop shedding
    // Its live particles after the last frame, and its desc (null for a stale handle).
    std::uint32_t particlesAlive(ParticleSystemId system) const;
    const particles::ParticleDesc* particleDesc(ParticleSystemId system) const;

    // Trails behind moving points (particles::Trail): the game moves the head every frame (or tick) on a clock of its
    // own; the renderer ages the strip by View::time's change since the last move, so it fades out after the head
    // stops. Drawn camera-facing, with an optional glow at the head.
    TrailId addTrail(const particles::TrailDesc& desc);
    void setTrail(TrailId trail, const particles::TrailDesc& desc);
    void moveTrail(TrailId trail, const glm::vec3& head, double time, bool teleport = false);
    // Off: the head stops recording and its glow goes out, the strip fades out where it is; on: a new strip.
    void setTrailEmitting(TrailId trail, bool emitting);
    void setTrailVisible(TrailId trail, bool visible);
    void clearTrail(TrailId trail);
    // Sparkles the head sheds while it emits: `perMeter` particles of `system` along each move, at their places, with
    // the head's velocity times the system's ParticleDesc::inherit (plus the system's start velocity). 0: none.
    void setTrailSparkles(TrailId trail, ParticleSystemId system, float perMeter);
    void removeTrail(TrailId trail);
    const particles::Trail* trail(TrailId trail) const; // null for a stale handle

    bool contains(MeshId mesh) const;
    bool contains(TextureId texture) const;
    bool contains(MaterialId material) const;
    bool contains(InstanceId instance) const;
    bool contains(LightId light) const;
    bool contains(ParticleSystemId system) const;
    bool contains(TrailId trail) const;
    bool contains(WakeId wake) const;
    // Instances that use a mesh or a material (0 for a stale handle).
    std::uint32_t meshUsers(MeshId mesh) const;
    std::uint32_t materialUsers(MaterialId material) const;
    std::uint32_t jointCount(MeshId mesh) const;       // MeshDesc::jointCount; 0: rigid (or a stale handle)
    std::uint32_t morphTargetCount(MeshId mesh) const; // MeshDesc::morphTargetCount (0 for a stale handle)
    std::uint32_t meshCount() const;
    std::uint32_t textureCount() const;
    std::uint32_t materialCount() const;
    std::uint32_t instanceCount() const;
    std::uint32_t lightCount() const;
    std::uint32_t particleSystemCount() const;
    std::uint32_t particleSlots() const; // the slots of every system together
    std::uint32_t trailCount() const;

private:
    friend class Renderer;
    friend class ModelAsset;
    friend class SceneAssets;
    friend class MeshStream;
    Result<MeshId> addMeshImpl(const MeshDesc& desc, detail::ClusterTree* prepared, bool pack = false);
    std::unique_ptr<detail::SceneImpl> m_impl;
};

} // namespace quench::render
