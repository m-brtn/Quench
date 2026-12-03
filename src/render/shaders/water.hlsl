// The water (src/render/Water.cpp, docs/water.md): the waves of a sea evaluated on the GPU every frame, and the
// surface drawn from them.
//
// The waves. A cascade's spectrum (quench/WaterField.h: QuenchWaveMode, two float4 per mode) is turned into the
// spectra of its eight fields at the frame's time (water_spectrum_cs), transformed along rows and then along columns
// by a radix-2 inverse FFT, one stage per pass between two buffers (water_fft_cs), and written into the cascade's
// layer of three textures (water_resolve_fs), whose mips are made afterwards. Buffers hold float4 elements only, so
// their layout is the same in SPIR-V, MSL, DXIL and WGSL: two per mode or texel, every cascade one after the other.
// Without compute shaders the last buffer is filled from water::Surface instead, and the rest is the same.
//
//   displacement  xyz: where the water point resting at a texel is, relative to its rest position (world x, y, z;
//                 the choppiness applied): what the vertices read
//   derivatives   xy: the height's slope over the rest position (x, z), zw: the stretch of the horizontal motion
//                 along x and z (the choppiness applied; negative where the water gathers)
//   extra         x: the shear of the horizontal motion (dDx/dz = dDz/dx), y: the mark of folded water: the
//                 cascade's own share of how far the surface is compressed (its Jacobian minus 1), kept at its lowest
//                 and let back up slowly, so that a crest that broke leaves its foam on the water it passed
//
// The surface. Rings of a square grid around the camera, each with cells twice the size of the one inside it
// (water_vs: positions from the vertex index, moved onto the next ring's grid toward the rim so that the rings join
// without a seam, displaced by the cascades at the mip level that fits the cells), shaded per pixel from the
// derivatives at the rest position (water_fs): the normal, the roughness of the waves a pixel does not resolve, the
// sky's and the sun's reflection, and under it the scene behind the water (copies of the image and the depth made
// before the water is drawn, water_copy_fs) through the water's absorption and scattering, and the foam.
//
// Bindings. Compute: uniform slot 0 WaterSimUniforms, read storage 0 the source, read-write storage 0 the target.
// water_resolve_fs: uniform slot 1 WaterResolveUniforms, sampler 0 the previous frame's extra, storage 0 the fields.
// The draw: uniform slot 0 FrameUniforms and slot 1 WaterDrawUniforms, vertex and fragment; vertex sampler 0 the
// displacement; fragment samplers 0 the derivatives, 1 the extra, 2 and 3 the image and the depth behind the water,
// 4 the sun's shadow cascades, 5 the weather maps (the clouds' shadow), 6 the sky cube; fragment uniform slot 2
// LightUniforms, the frame's local lights (the surfaces' own).

#include "quench/Bindings.hlsli"

#include "WaterUniforms.h"

// ---------------------------------------------------------------- the waves

#if defined(QUENCH_ENTRY_water_spectrum_cs) || defined(QUENCH_ENTRY_water_fft_cs)
#include "quench/WaterField.h"

StructuredBuffer<float4> source : QUENCH_STORAGE(0);
RWStructuredBuffer<float4> target : QUENCH_RW_STORAGE(0);
cbuffer SimBlock : QUENCH_UNIFORM(0) {
    WaterSimUniforms sim;
};
#endif

#if defined(QUENCH_ENTRY_water_spectrum_cs)
// Every mode's fields at the frame's time.
[numthreads(QUENCH_WATER_GROUP, QUENCH_WATER_GROUP, 1)]
void water_spectrum_cs(uint3 id : SV_DispatchThreadID) {
    const uint n = uint(sim.grid.x);
    if (id.x >= n || id.y >= n) return;
    const uint e = ((id.z * n + id.y) * n + id.x) * 2u;
    QuenchWaveMode m;
    m.amplitude = source[e];
    m.wave = source[e + 1u];
    const QuenchWaveSignals s = quenchWaveSignals(m, sim.stage.x);
    target[e] = s.a;
    target[e + 1u] = s.b;
}
#endif

#if defined(QUENCH_ENTRY_water_fft_cs)
uint waterReverse(uint v, uint bits) {
    uint r = 0u;
    for (uint b = 0u; b < bits; ++b) {
        r = (r << 1) | (v & 1u);
        v >>= 1;
    }
    return r;
}

float4 waterTimes(float4 v, float2 w) {
    return float4(v.x * w.x - v.y * w.y, v.x * w.y + v.y * w.x, v.z * w.x - v.w * w.y, v.z * w.y + v.w * w.x);
}

// One stage of the transform (the unnormalized one with exp(+i 2 pi j k / n), as water::Surface's): element j of a
// row (or a column) from the two of the stage before that it is made of.
[numthreads(QUENCH_WATER_GROUP, QUENCH_WATER_GROUP, 1)]
void water_fft_cs(uint3 id : SV_DispatchThreadID) {
    const uint n = uint(sim.grid.x);
    if (id.x >= n || id.y >= n) return;
    const uint stage = uint(sim.stage.x);
    const bool column = sim.stage.y > 0.5;
    const uint along = column ? id.y : id.x;
    const uint across = column ? id.x : id.y;
    const uint half = 1u << stage;
    const uint k = along & (half - 1u);
    uint ia = (along & ~((half << 1) - 1u)) + k;
    uint ib = ia + half;
    if (stage == 0u) {
        const uint bits = uint(sim.grid.y);
        ia = waterReverse(ia, bits);
        ib = waterReverse(ib, bits);
    }
    const uint first = id.z * n * n;
    const uint ea = (first + (column ? ia * n + across : across * n + ia)) * 2u;
    const uint eb = (first + (column ? ib * n + across : across * n + ib)) * 2u;
    const float angle = 6.28318531 * float(k) / float(half << 1);
    const float2 w = float2(cos(angle), sin(angle));
    const float4 t0 = waterTimes(source[eb], w);
    const float4 t1 = waterTimes(source[eb + 1u], w);
    const float sign = (along & half) != 0u ? -1.0 : 1.0;
    const uint e = (first + id.y * n + id.x) * 2u;
    target[e] = source[ea] + t0 * sign;
    target[e + 1u] = source[ea + 1u] + t1 * sign;
}
#endif

#if defined(QUENCH_ENTRY_water_resolve_fs)
#include "quench/Fullscreen.hlsli"

Texture2DArray<float4> historyTex : QUENCH_TEXTURE(0);
SamplerState historySampler : QUENCH_SAMPLER(0);
StructuredBuffer<float4> fields : QUENCH_STORAGE(1);
cbuffer ResolveBlock : QUENCH_UNIFORM(1) {
    WaterResolveUniforms wr;
};

struct ResolveOut {
    float4 displacement : SV_Target0;
    float4 derivatives : SV_Target1;
    float4 extra : SV_Target2;
};

ResolveOut water_resolve_fs(FullscreenOut i) {
    const uint n = uint(wr.grid.x);
    const uint2 p = min(uint2(i.position.xy), uint2(n - 1u, n - 1u));
    const uint e = ((uint(wr.grid.y) * n + p.y) * n + p.x) * 2u;
    const float4 a = fields[e];      // Dx, Dz, Dy, dDx/dz
    const float4 b = fields[e + 1u]; // dDy/dx, dDy/dz, dDx/dx, dDz/dz
    const float chop = wr.grid.z;
    const float2 stretch = b.zw * chop;
    const float shear = a.w * chop;
    // How far the cascade's own motion compresses the water here: the Jacobian of rest -> moved, minus 1.
    const float fold = (1.0 + stretch.x) * (1.0 + stretch.y) - shear * shear - 1.0;
    float mark = fold;
    [branch] if (wr.grid.w > 0.5) {
        const float3 at = float3((float2(p) + 0.5) / float(n), wr.grid.y);
        mark = min(fold, historyTex.SampleLevel(historySampler, at, 0.0).g + wr.foam.x);
    }
    ResolveOut o;
    o.displacement = float4(a.x * chop, a.z, a.y * chop, 1.0);
    o.derivatives = float4(b.x, b.y, stretch.x, stretch.y);
    o.extra = float4(shear, mark, 0.0, 1.0);
    return o;
}
#endif

// ---------------------------------------------------------------- the scene behind the water

#if defined(QUENCH_ENTRY_water_copy_fs)
#include "quench/Fullscreen.hlsli"

Texture2D<float4> colorTex : QUENCH_TEXTURE(0);
SamplerState colorSampler : QUENCH_SAMPLER(0);
Texture2D<float> depthTex : QUENCH_TEXTURE(1);
SamplerState depthSampler : QUENCH_SAMPLER(1);

struct CopyOut {
    float4 color : SV_Target0;
    float4 depth : SV_Target1;
};

CopyOut water_copy_fs(FullscreenOut i) {
    CopyOut o;
    o.color = colorTex.SampleLevel(colorSampler, i.uv, 0.0);
    o.depth = float4(depthTex.SampleLevel(depthSampler, i.uv, 0.0), 0.0, 0.0, 1.0);
    return o;
}
#endif

// ---------------------------------------------------------------- the surface

#if defined(QUENCH_ENTRY_water_vs) || defined(QUENCH_ENTRY_water_fs)
#include "quench/Frame.hlsli"

cbuffer WaterDrawBlock : QUENCH_UNIFORM(1) {
    WaterDrawUniforms wd;
};

struct WaterVaryings {
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    // xy: the rest position of the water here (world xz), z: how much of the waves is left (they fade out toward
    // the last ring's rim; the skirt beyond it is flat)
    float3 rest : TEXCOORD1;
};
#endif

#if defined(QUENCH_ENTRY_water_vs)
Texture2DArray<float4> displacementTex : QUENCH_TEXTURE(0);
SamplerState displacementSampler : QUENCH_SAMPLER(0);

WaterVaryings water_vs(uint vid : SV_VertexID) {
    const float cells = wd.ring.w;
    const uint side = uint(cells) + 1u;
    const float2 index = float2(float(vid % side), float(vid / side));
    float2 xz;
    float3 moved = float3(0.0, 0.0, 0.0);
    float left = 0.0;
    if (wd.morph.w > 1.5) {
        // The skirt: 3 x 3 cells whose middle one (not drawn) is the last ring; the outer vertices are far away.
        const float2 d = index - 1.5;
        xz = wd.ring.xy + sign(d) * float2(abs(d.x) > 1.0 ? wd.morph.x : wd.ring.z,
                                           abs(d.y) > 1.0 ? wd.morph.x : wd.ring.z);
    } else {
        const float2 cell = index - 0.5 * cells;
        xz = wd.ring.xy + cell * wd.ring.z;
        const float2 off = abs(xz - quenchFrame.cameraPos.xz);
        const float morph = saturate((max(max(off.x, off.y), wd.morph.z) - wd.morph.x) * wd.morph.y);
        // The vertices at odd places move onto the even ones below them: the next ring's grid.
        xz -= frac(cell * 0.5) * (2.0 * wd.ring.z * morph);
        const float spacing = wd.ring.z * (1.0 + morph);
        left = 1.0;
        if (wd.morph.w > 0.5) {
            const float2 fromCentre = abs(xz - wd.ring.xy) / (0.5 * cells * wd.ring.z);
            left = 1.0 - smoothstep(0.7, 0.95, max(fromCentre.x, fromCentre.y));
        }
        const int count = int(wd.place.y);
        const float n = wd.place.z;
        for (int c = 0; c < count; ++c) {
            // The level whose texels are as large as the cells: waves the grid cannot show are not in it.
            const float lod = log2(max(spacing * wd.patches[c] * n, 1.0));
            if (lod < wd.place.w) {
                const float3 at = float3(xz * wd.patches[c] + 0.5 / n, float(c));
                moved += displacementTex.SampleLevel(displacementSampler, at, lod).xyz;
            }
        }
        moved *= left;
    }
    WaterVaryings o;
    o.world = float3(xz.x + moved.x, wd.place.x + moved.y, xz.y + moved.z);
    o.rest = float3(xz, left);
    o.position = mul(quenchFrame.viewProj, float4(o.world, 1.0));
    return o;
}
#endif

#if defined(QUENCH_ENTRY_water_fs)
#include "quench/Brdf.hlsli"
#include "quench/Clouds.hlsli"
#include "quench/Fog.hlsli"
#include "quench/Shadows.hlsli"

Texture2DArray<float4> derivativesTex : QUENCH_TEXTURE(0);
SamplerState derivativesSampler : QUENCH_SAMPLER(0);
Texture2DArray<float4> extraTex : QUENCH_TEXTURE(1);
SamplerState extraSampler : QUENCH_SAMPLER(1);
Texture2D<float4> behindTex : QUENCH_TEXTURE(2);
SamplerState behindSampler : QUENCH_SAMPLER(2);
Texture2D<float> behindDepthTex : QUENCH_TEXTURE(3);
SamplerState behindDepthSampler : QUENCH_SAMPLER(3);
Texture2DArray<float> waterShadowMap : QUENCH_TEXTURE(4);
SamplerState waterShadowSampler : QUENCH_SAMPLER(4);
Texture2D<float4> waterWeatherMaps : QUENCH_TEXTURE(5);
SamplerState waterWeatherSampler : QUENCH_SAMPLER(5);
TextureCube<float4> waterSkyCube : QUENCH_TEXTURE(6);
SamplerState waterSkyCubeSampler : QUENCH_SAMPLER(6);

// The frame's local lights and the screen tiles they reach, as the surfaces have them (quench/Surface.hlsli). Of
// them the point and spot lights light the water: a glint on the surface, the foam, and the water itself, which
// scatters their light toward the viewer (a lamp under the water glows in the water's colour).
cbuffer WaterLightBlock : QUENCH_UNIFORM(2) {
    LightUniforms waterLights;
};

// Samples of a light's glow along the line through the water.
static const int kWaterGlowSteps = 5;
// The nearest the line is taken to pass a light (m): a point's glow grows without bound toward the point.
static const float kWaterGlowNear = 0.12;
// The share of the scattered light that goes one way (1/sr). WaterLook::scattering is what a metre of water sends
// back: spread over the back hemisphere. (The sun's light from deep water, a third of scattering / extinction of
// what enters, over pi, is within a third of what this gives for it.)
static const float kWaterGlowPhase = 0.159;

uint3 waterLightTile(float2 uv) {
    const float2 at = saturate(uv);
    const int x = min(int(at.x * float(QUENCH_LIGHT_TILES_X)), QUENCH_LIGHT_TILES_X - 1);
    const int y = min(int(at.y * float(QUENCH_LIGHT_TILES_Y)), QUENCH_LIGHT_TILES_Y - 1);
    const float3 set = waterLights.tiles[y * QUENCH_LIGHT_TILES_X + x].xyz;
    return uint3(uint(set.x), uint(set.y), uint(set.z));
}
bool waterLightInTile(uint3 tile, int k) {
    const int word = k / QUENCH_LIGHT_TILE_BITS;
    const uint bits = word == 0 ? tile.x : (word == 1 ? tile.y : tile.z);
    return ((bits >> uint(k - word * QUENCH_LIGHT_TILE_BITS)) & 1u) != 0u;
}

// How much of a point or spot light's intensity arrives at a place, times the square of the distance: the window to
// zero at its range and a spot's cone, as the surfaces have them. `toLight`: from the place to the light, `d2`: its
// length squared.
float waterLightWindow(LocalLight light, float3 toLight, float d2) {
    const float r = d2 / max(light.positionRange.w * light.positionRange.w, 1e-6);
    const float window = saturate(1.0 - r * r);
    float share = window * window;
    if (int(light.color.w) == 2) {
        const float t = saturate((dot(-toLight * rsqrt(d2), light.direction.xyz) - light.direction.w) * light.cone.x);
        share *= t * t;
    }
    return share;
}

// The anisotropy of the waves' samplers (src/render/Water.cpp): a pixel's footprint is filtered along its long axis
// up to this many times its short one.
static const float kWaterAnisotropy = 8.0;
// Where the folded water's mark (the surface's Jacobian minus 1, kept low for a while) starts to show as foam and
// where the foam is closed: the water breaks where the waves have pressed it to about half its width, which is
// what leaves the share of whitecaps a wind of that speed has at sea (some thousandths in a breeze, some hundredths
// in a gale).
static const float kWaterFoamStart = -0.36;
static const float kWaterFoamFull = -0.66;

float2 waterHash2(float2 p) {
    const float3 q = frac(float3(p.x, p.y, p.x) * float3(0.1031, 0.1030, 0.0973));
    const float3 r = q + dot(q, q.yzx + 33.33);
    return frac((r.xx + r.yz) * r.zy);
}

// Bubbles: points scattered one per unit cell; 0 on the walls between two points' cells, more inside a cell.
float waterCells(float2 p) {
    const float2 cell = floor(p);
    const float2 f = p - cell;
    float nearest = 8.0, second = 8.0;
    for (int j = -1; j <= 1; ++j) {
        for (int k = -1; k <= 1; ++k) {
            const float2 o = float2(float(k), float(j));
            const float2 d = o + waterHash2(cell + o) - f;
            const float dist = dot(d, d);
            if (dist < nearest) {
                second = nearest;
                nearest = dist;
            } else if (dist < second) {
                second = dist;
            }
        }
    }
    return sqrt(second) - sqrt(nearest);
}

// How foam of a cover (0..1) lies on the water at a place that travels with it: closed where the cover is full, a
// lace of bubble walls where it thins, nothing in between them at the end. `footprint`: the pixel's size (m).
float waterFoamLace(float2 at, float cover, float footprint) {
    const float2 warp = float2(valueNoise(at * 0.9), valueNoise(at * 0.9 + 37.0)) - 0.5;
    const float fine = saturate(1.0 - 2.4 * waterCells(at * 3.1 + warp * 1.7));
    const float wide = saturate(1.0 - 1.9 * waterCells(at * 0.83 + warp * 0.9 + 11.0));
    float lace = 0.55 * fine + 0.45 * wide;
    // Bubbles smaller than the pixel are their mean.
    lace = lerp(lace, 0.4, saturate(footprint * 2.0 - 0.3));
    return saturate(cover * 2.1 - (1.0 - lace) * 1.05 * (1.0 - cover * cover));
}

// The mean square slope of the waves that a mip level of a cascade's textures does not show.
float waterHidden(int cascade, float lod) {
    const float l = clamp(lod, 0.0, float(QUENCH_WATER_SLOPE_LEVELS - 1));
    const int k = int(l);
    const int next = min(k + 1, QUENCH_WATER_SLOPE_LEVELS - 1);
    return lerp(wd.slopes[k][cascade], wd.slopes[next][cascade], l - float(k));
}

// The view distance (along the camera's axis, m) of what was drawn before the water at a uv; very far for the sky.
float waterBehindDepth(float2 uv) {
    return wd.lens.z / max(behindDepthTex.SampleLevel(behindDepthSampler, uv, 0.0), 1e-7);
}

float4 water_fs(WaterVaryings i) : SV_Target0 {
    const float3 camera = quenchFrame.cameraPos.xyz;
    const float3 toCamera = camera - i.world;
    const float3 V = toCamera / max(length(toCamera), 1e-4);
    const float2 uv = i.position.xy * quenchFrame.screen.zw;
    const int count = int(wd.place.y);
    const float n = wd.place.z;

    // The pixel's footprint on the water at rest (m): its long and its short side.
    const float2 rx = ddx(i.rest.xy), ry = ddy(i.rest.xy);
    const float lx = dot(rx, rx), ly = dot(ry, ry);
    const float longSide = sqrt(max(lx, ly)), shortSide = sqrt(min(lx, ly));

    // The waves the pixel resolves, from the cascades' textures, and the mean square slope of those it does not:
    // the sampler filters along the long side, which hides the waves across it up to its length.
    float2 slope = float2(0.0, 0.0);
    float3 stretch = float3(0.0, 0.0, 0.0); // along x, along z, shear
    float mark = 0.0;
    float hidden = 0.0;
    for (int c = 0; c < count; ++c) {
        const float texels = wd.patches[c] * n; // per metre
        const float lod = log2(max(max(shortSide, longSide / kWaterAnisotropy) * texels, 1e-6));
        hidden += 0.5 * (waterHidden(c, lod) + waterHidden(c, log2(max(longSide * texels, 1e-6))));
        [branch] if (lod < wd.place.w) {
            const float3 at = float3(i.rest.xy * wd.patches[c] + 0.5 / n, float(c));
            const float2 gx = rx * wd.patches[c], gy = ry * wd.patches[c];
            const float4 d = derivativesTex.SampleGrad(derivativesSampler, at, gx, gy);
            const float4 e = extraTex.SampleGrad(extraSampler, at, gx, gy);
            slope += d.xy;
            stretch += float3(d.z, d.w, e.x);
            mark += e.y;
        }
    }
    slope *= i.rest.z;
    stretch *= i.rest.z;
    mark *= i.rest.z;
    const float resolvable = dot(wd.slopes[QUENCH_WATER_SLOPE_LEVELS - 1], float4(1.0, 1.0, 1.0, 1.0));
    const float hiddenShare = saturate(hidden / max(resolvable, 1e-6));
    const float variance = clamp(hidden + wd.waves.x, 1e-5, 0.6);

    // The normal: the height's slope over the moved water (through the inverse of rest -> moved, as
    // water::Surface::normal).
    const float jxx = 1.0 + stretch.x, jzz = 1.0 + stretch.y, jxz = stretch.z;
    const float det = max(jxx * jzz - jxz * jxz, 0.2);
    const float2 steep = float2(jzz * slope.x - jxz * slope.y, jxx * slope.y - jxz * slope.x) / det;
    float3 N = normalize(float3(-steep.x, 1.0, -steep.y));
    // A slope that faces away from the viewer (the far side of a crest between two vertices) is turned to the edge.
    const float facing = dot(N, V);
    if (facing < 0.03) N = normalize(N + V * (0.03 - facing));
    const float NdotV = saturate(dot(N, V));

    // The unresolved waves as a roughness (GGX alpha^2 = their mean square slope), and the mean Fresnel reflectance
    // of a surface that rough (Bruneton, Neyret and Holzschuch 2010, "Real-time realistic ocean lighting using
    // seamless transitions from geometry to BRDF", their fit): a rough sea reflects much less at the horizon than a
    // mirror would.
    const float alpha = sqrt(variance);
    const float rough = sqrt(alpha);
    const float sigma = sqrt(0.5 * variance);
    const float fresnel =
        0.02 + 0.98 * pow(1.0 - NdotV, 5.0 * exp(-2.69 * sigma)) / (1.0 + 22.7 * pow(sigma, 1.5));

    // The sun on the surface, under the clouds and the scene's shadows.
    const float3 L = quenchFrame.sunDir.xyz;
    float3 sun = quenchFrame.sunColor.rgb * quenchFrame.sunDir.w;
    [branch] if (quenchFrame.cloudShadow.w > 0.0) {
        sun *= quenchCloudShadow(waterWeatherMaps, waterWeatherSampler, i.world);
    }
    [branch] if (quenchFrame.sunDir.w > 0.0 && quenchFrame.shadowParams.x > 0.0) {
        sun *= shadowFactor(waterShadowMap, waterShadowSampler, i.world, float3(0.0, 1.0, 0.0), 1);
    }
    const float3 ambient = quenchFrame.skyAmbient.rgb;

    // What is behind the water, seen bent by the surface's slope and through the water between: the copy of the
    // image at a uv moved against the slope, by more the deeper the water is there.
    const float surfaceDepth = quenchViewDepth(i.world);
    const float straight = max(waterBehindDepth(uv) - surfaceDepth, 0.0);
    const float3 tilt = mul(quenchFrame.view, float4(N.x, 0.0, N.z, 0.0)).xyz;
    const float2 bend = float2(-tilt.x, tilt.y) * wd.lens.xy * (0.3 * min(straight, 3.0) / max(surfaceDepth, 0.05));
    float2 bentUv = clamp(uv + bend, quenchFrame.screen.zw, 1.0 - quenchFrame.screen.zw);
    float bedDepth = waterBehindDepth(bentUv);
    if (bedDepth < surfaceDepth) {
        // The bent line would show something in front of the water.
        bentUv = uv;
        bedDepth = surfaceDepth + straight;
    }
    const float3 ray = quenchViewRay(bentUv);
    const float3 bed = camera + ray * (min(bedDepth, 1e5) / max(dot(ray, quenchFrame.cameraFwd.xyz), 1e-3));
    const float path = distance(bed, i.world);          // through the water toward the viewer (m)
    const float below = max(i.world.y - bed.y, 0.0);    // the bed under the surface (m)
    const float3 extinction = wd.absorption.rgb + wd.scattering.rgb;
    // The sun's light went down to the bed along its refracted direction before it came up along the view.
    const float sunSlant = 1.0 / sqrt(1.0 - (1.0 - L.y * L.y) / 1.777);
    const float3 through = exp(-extinction * (path + below * sunSlant));
    float3 under = behindTex.SampleLevel(behindSampler, bentUv, 0.0).rgb * through;
    // The water's own colour: the light it scatters back, all of it where no bed shows (the reflectance of deep
    // water, a third of scattering / extinction, times the light that enters).
    const float3 deep = 0.33 * wd.scattering.rgb / max(extinction, 1e-6);
    const float3 entering = sun * (saturate(L.y) / QUENCH_PI) + ambient;
    under += deep * entering * (1.0 - exp(-extinction * (path + below)));
    // The sun through a crest between it and the viewer: thin water lit from behind glows in the water's colour.
    const float crest = saturate((i.world.y - wd.place.x) / max(wd.waves.y, 0.05) * 1.6 + 0.15);
    const float back = pow(saturate(dot(L, -V)), 4.0) * pow(saturate(0.5 - 0.5 * dot(L, N)), 2.0);
    const float3 tint = wd.scattering.rgb / max(max(wd.scattering.r, max(wd.scattering.g, wd.scattering.b)), 1e-6);
    under += tint * exp(-wd.absorption.rgb * 1.5) * sun * (crest * back * 0.35);

    // The point and spot lights that reach this pixel's tile of the screen. On the surface: their glint and their
    // light on the foam, for the lights on its outer side (no shadows). In the water: the light it scatters toward
    // the viewer along the line to what is behind it, which also lights the foam from below. A point's light falls
    // with the square of the distance, so the
    // line is sampled at equal angles as seen from the light (Kulla and Fajardo 2012, "Importance sampling techniques
    // for path tracing in participating media"), where the samples weigh the same; the water takes its share of the
    // light on the way from the lamp (for a lamp over the water: the part of the way under the level) and on the way
    // up to the surface.
    float3 localGlint = float3(0.0, 0.0, 0.0);
    float3 localLit = float3(0.0, 0.0, 0.0);
    const int lights = int(waterLights.count.x);
    [branch] if (lights > 0) {
        float3 glow = float3(0.0, 0.0, 0.0);
        const float3 into = (bed - i.world) / max(path, 1e-4);
        const uint3 lightTile = waterLightTile(uv);
        for (int k = 0; k < lights; ++k) {
            if (!waterLightInTile(lightTile, k)) continue;
            const LocalLight light = waterLights.lights[k];
            const int type = int(light.color.w);
            if (type != 1 && type != 2) continue;
            const float3 toLight = light.positionRange.xyz - i.world;
            const float range = light.positionRange.w;
            const float d2 = max(dot(toLight, toLight), 1e-4);
            const float facingLight = dot(N, toLight);
            [branch] if (facingLight > 0.0 && d2 < range * range) {
                const float3 Ll = toLight * rsqrt(d2);
                const float nl = saturate(facingLight * rsqrt(d2));
                const float3 Hl = normalize(Ll + V);
                const float3 arrives = light.color.rgb * (waterLightWindow(light, toLight, d2) / d2);
                const float f = 0.02 + 0.98 * pow(1.0 - saturate(dot(V, Hl)), 5.0);
                localGlint += arrives * (ggxSpec(saturate(dot(N, Hl)), max(NdotV, 1e-3), nl, rough) * nl * f);
                localLit += arrives * ((0.25 + 0.75 * nl) / QUENCH_PI);
            }
            // The part of the line inside the light's range.
            const float along = dot(toLight, into);
            const float h2 = max(d2 - along * along, 0.0);
            [branch] if (h2 < range * range) {
                const float half = sqrt(range * range - h2);
                const float t0 = max(along - half, 0.0), t1 = min(along + half, path);
                [branch] if (t1 > t0) {
                    const float h = max(sqrt(h2), max(kWaterGlowNear, light.cone.z));
                    const float a0 = atan((t0 - along) / h), a1 = atan((t1 - along) / h);
                    float3 sum = float3(0.0, 0.0, 0.0);
                    for (int s = 0; s < kWaterGlowSteps; ++s) {
                        const float t = along + h * tan(lerp(a0, a1, (float(s) + 0.5) / float(kWaterGlowSteps)));
                        const float3 at = i.world + into * t;
                        const float3 d = light.positionRange.xyz - at;
                        const float dd = max(dot(d, d), 1e-4);
                        const float wet = d.y <= 0.0 || light.positionRange.y <= wd.place.x
                                              ? 1.0
                                              : saturate((wd.place.x - at.y) / d.y);
                        sum += exp(-extinction * (sqrt(dd) * wet + t)) * waterLightWindow(light, d, dd);
                    }
                    glow += light.color.rgb * sum * ((a1 - a0) / (h * float(kWaterGlowSteps)));
                }
            }
        }
        const float3 upwelling = glow * wd.scattering.rgb * kWaterGlowPhase;
        under += upwelling;
        // Foam over water that glows is lit from below: about half of that light comes through it.
        localLit += 0.5 * upwelling;
    }

    // The sky's reflection. Of the waves the pixel does not resolve, the viewer sees more of the slopes that face
    // them, the more the flatter they look across the water: on average the surface leans toward the viewer (by the
    // slopes' variance times the tangent of the view's angle from the normal, at most 1.25 standard deviations),
    // and the sea shows the sky from higher up than a mirror would: darker and bluer than the horizon behind it.
    // A slope that would reflect the water itself reflects the sky above it.
    const float3 across = V - N * NdotV;
    const float lean = sigma * sigma * length(across) / max(NdotV, 1e-3);
    const float leaning = lean / sqrt(1.0 + lean * lean / (1.57 * sigma * sigma));
    const float3 seen = normalize(N + across * (leaning / max(length(across), 1e-4)));
    float3 R = reflect(-V, seen);
    R = normalize(float3(R.x, abs(R.y) + 0.02, R.z));
    const float3 sky = quenchSkyReflection(waterSkyCube, waterSkyCubeSampler, R, rough);
    const float3 H = normalize(L + V);
    const float NdotL = saturate(dot(N, L));
    const float glintF = 0.02 + 0.98 * pow(1.0 - saturate(dot(V, H)), 5.0);
    const float3 glint =
        sun * (ggxSpec(saturate(dot(N, H)), max(NdotV, 1e-3), NdotL, rough) * NdotL * glintF) + localGlint;

    float3 color = lerp(under, sky, saturate(fresnel)) + glint;

    // The foam: where the surface is, or lately was, folded (the mark), broken up by bubbles that travel with the
    // water; where the pixel no longer resolves the waves that break, the share of the sea they whiten on average.
    const float amount = wd.foam.w;
    const float broken = saturate((kWaterFoamStart - mark * min(amount, 4.0)) / (kWaterFoamStart - kWaterFoamFull));
    [branch] if (amount > 0.0 && (broken > 0.0 || hiddenShare > 0.35)) {
        const float3 lit = sun * ((0.25 + 0.75 * NdotL) / QUENCH_PI) + ambient + localLit;
        // Air under the surface around the foam: the water is paler and greener there.
        const float aerated = saturate(broken * 1.5) * (1.0 - smoothstep(0.35, 0.9, hiddenShare));
        color = lerp(color, (0.55 * tint + 0.25) * wd.foam.rgb * lit, 0.45 * aerated);
        float cover = waterFoamLace(i.rest.xy, broken, longSide);
        cover = lerp(cover, wd.waves.z * min(amount, 2.0), smoothstep(0.35, 0.9, hiddenShare));
        color = lerp(color, wd.foam.rgb * lit, saturate(cover));
    }

    const float4 fog = fogAt(i.world, camera);
    color = lerp(color, fog.rgb, fog.a);
    // The water's edge on a shore: the first centimetres of depth fade in over what is behind.
    const float edge = saturate(straight * 12.0);
    color = lerp(behindTex.SampleLevel(behindSampler, uv, 0.0).rgb, color, edge);
    return float4(color, 1.0);
}
#endif
