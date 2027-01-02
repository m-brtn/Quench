// The passes of quench::render::Renderer around the surface shaders: shadow casters, sky, motion vectors, temporal
// anti-aliasing, bloom, tone mapping and FXAA. Moved from TrailForge (shaders/scene.hlsl at b97883e) and generalized:
// the game's time of day and choice of sky stay in the game.
//
// Bindings: vertex and fragment uniform slot 0 hold FrameUniforms (quench/Frame.hlsli); the fullscreen passes take
// PostUniforms in fragment slot 1 and their inputs as textures from slot 0.

#include "quench/Bindings.hlsli"
#include "quench/Common.hlsli"
#include "quench/Fog.hlsli"
#include "quench/Frame.hlsli"
#include "quench/Fullscreen.hlsli"
#include "quench/SceneUniforms.h"
#include "NightSky.hlsli"
#include "quench/Tonemap.hlsli"

#include "PostUniforms.h"
#if defined(QUENCH_ENTRY_tonemap_far_fs)
#define QUENCH_ENTRY_tonemap_fs 1
#endif

float2 clipToUv(float4 c) {
    const float2 n = c.xy / c.w;
    return float2(n.x * 0.5 + 0.5, 0.5 - n.y * 0.5);
}

#if defined(QUENCH_ENTRY_bloom_down_fs)
// One pixel whose value is not a number would spread over the bloom's levels as a black square. It sends no light then.
// Past the range of the image a value counts as the most the image holds.
float3 finite(float3 c) {
    const uint3 bits = asuint(c) & 0x7fffffffu;
    const float3 held = min(c, 65504.0);
    return float3(bits.x > 0x7f800000u ? 0.0 : held.x, bits.y > 0x7f800000u ? 0.0 : held.y,
                  bits.z > 0x7f800000u ? 0.0 : held.z);
}
#endif

// ---------------------------------------------------------------- shadow casters
// Solid casters without a cut-out: depth only. Cut-out and translucent casters run their surface in the cascades
// (surface_shadow_fs and surface_transmittance_fs in quench/SurfaceEntries.hlsli).

#if defined(QUENCH_ENTRY_shadow_vs) || defined(QUENCH_ENTRY_depth_vs) || defined(QUENCH_ENTRY_velocity_obj_vs) || \
    defined(QUENCH_ENTRY_velocity_skin_vs)
cbuffer QuenchDrawBlock : QUENCH_UNIFORM(1) {
    DrawUniforms draw;
};
#endif

#if defined(QUENCH_ENTRY_shadow_vs)
StructuredBuffer<InstanceData> instances : QUENCH_STORAGE(0);

float4 shadow_vs(float3 position : TEXCOORD0, uint instance : SV_InstanceID) : SV_Position {
    const InstanceData inst = instances[uint(draw.info.x) + instance];
    return mul(quenchFrame.shadowViewProj[int(draw.info.y)], mul(inst.model, float4(position, 1.0)));
}
#endif

#if defined(QUENCH_ENTRY_depth_vs)
StructuredBuffer<InstanceData> instances : QUENCH_STORAGE(0);

// The camera's depth of plain surfaces (the ray tracing prepass).
float4 depth_vs(float3 position : TEXCOORD0, uint instance : SV_InstanceID) : SV_Position {
    const InstanceData inst = instances[uint(draw.info.x) + instance];
    return mul(quenchFrame.viewProj, mul(inst.model, float4(position, 1.0)));
}
#endif

#if defined(QUENCH_ENTRY_shadow_fs)
void shadow_fs() {}
#endif

// ---------------------------------------------------------------- sky

#if defined(QUENCH_ENTRY_sky_fs)
// Behind everything: drawn with a GreaterOrEqual test at depth 0 after the opaque surfaces.
float4 sky_fs(FullscreenOut vin) : SV_Target0 {
    const float3 dir = quenchViewRay(vin.uv);
    float3 col = quenchVisibleSky(skyRadiance(dir), dir);
    // Horizon haze matches the fog color.
    if (quenchFrame.fogParams.x > 0.0) {
        const float4 fog = quenchSkyFog(dir);
        col = lerp(col, fog.rgb, fog.a * quenchFrame.fogColor.w);
    }
    return float4(col, 1.0);
}
#endif

// ---------------------------------------------------------------- fullscreen passes

#if defined(QUENCH_ENTRY_sky_face_fs) || defined(QUENCH_ENTRY_velocity_fs) || defined(QUENCH_ENTRY_taa_fs) || defined(QUENCH_ENTRY_steady_fs) || defined(QUENCH_ENTRY_bloom_down_fs) || \
    defined(QUENCH_ENTRY_bloom_up_fs) || defined(QUENCH_ENTRY_tonemap_fs) || defined(QUENCH_ENTRY_fxaa_fs) || defined(QUENCH_ENTRY_eye_fs)
cbuffer PostBlock : QUENCH_UNIFORM(1) {
    PostUniforms post;
};
#endif

#if defined(QUENCH_ENTRY_sky_face_fs)
#include "quench/Clouds.hlsli"
#include "quench/Cube.hlsli"

// A face (params.x) of the clear sky's cube, which surfaces reflect (SkyCube): without the sun's disc.
float4 sky_face_fs(FullscreenOut vin) : SV_Target0 {
    return float4(quenchCloudySky(quenchCubeDirection(int(post.params.x), vin.uv)), 1.0);
}
#endif

#if defined(QUENCH_ENTRY_velocity_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);

// Camera motion: screen offset since the previous frame of the point seen at this pixel (uv units). Points at
// infinity (the sky) stay homogeneous, so only the camera's rotation moves them.
float4 velocity_fs(FullscreenOut vin) : SV_Target0 {
    const float d = depthTex.Load(int3(vin.position.xy, 0));
    const float2 ndc = float2(vin.uv.x * 2.0 - 1.0, 1.0 - vin.uv.y * 2.0);
    const float4 w = mul(quenchFrame.invViewProj, float4(ndc, d, 1.0));
    const float2 v = clipToUv(mul(quenchFrame.viewProjStable, w)) - clipToUv(mul(quenchFrame.prevViewProj, w));
    return float4(v, 0.0, 1.0);
}
#endif

#if defined(QUENCH_ENTRY_depth_copy_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);

// The depth of what stands behind the transparent surfaces, for those that fade in front of it (MaterialDesc::softness):
// the depth itself is bound for their test.
float4 depth_copy_fs(FullscreenOut i) : SV_Target0 {
    return float4(depthTex.SampleLevel(depthSampler, i.uv, 0.0), 0.0, 0.0, 1.0);
}
#endif

#if defined(QUENCH_ENTRY_velocity_front_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture2D<float> solidTex : QUENCH_TEXTURE(1);
SamplerState solidSampler : QUENCH_SAMPLER(1);

// The camera's motion of what has come in front since the motion of the solid surfaces was drawn for the rays (their
// depth in solidTex): a water's surface. With the motion of its bed, or of the sky behind it, its ripples and its foam
// would smear as soon as the camera travels.
float4 velocity_front_fs(FullscreenOut vin) : SV_Target0 {
    const int3 p = int3(vin.position.xy, 0);
    const float d = depthTex.Load(p);
    if (d <= solidTex.Load(p) * 1.00001) discard; // reversed depth
    const float2 ndc = float2(vin.uv.x * 2.0 - 1.0, 1.0 - vin.uv.y * 2.0);
    const float4 w = mul(quenchFrame.invViewProj, float4(ndc, d, 1.0));
    const float2 v = clipToUv(mul(quenchFrame.viewProjStable, w)) - clipToUv(mul(quenchFrame.prevViewProj, w));
    return float4(v, 0.0, 1.0);
}
#endif

struct VelocityOut {
    float4 position : SV_Position;
    float4 cur : TEXCOORD0;
    float4 prev : TEXCOORD1;
};

#if defined(QUENCH_ENTRY_velocity_obj_vs)
StructuredBuffer<VelocityInstance> moved : QUENCH_STORAGE(0);

// Instances that moved since the previous frame, over the camera velocity, with their previous transform.
VelocityOut velocity_obj_vs(float3 position : TEXCOORD0, uint instance : SV_InstanceID) {
    const VelocityInstance inst = moved[uint(draw.info.x) + instance];
    VelocityOut o;
    const float4 world = mul(inst.model, float4(position, 1.0));
    o.position = mul(quenchFrame.viewProj, world); // jittered, as the depth it is tested against
    o.cur = mul(quenchFrame.viewProjStable, world);
    o.prev = mul(quenchFrame.prevViewProj, mul(inst.prevModel, float4(position, 1.0)));
    return o;
}
#endif

#if defined(QUENCH_ENTRY_velocity_skin_vs)
StructuredBuffer<VelocityInstance> moved : QUENCH_STORAGE(0);

// Skinned instances: the previous frame's skinned position comes from a second vertex buffer.
VelocityOut velocity_skin_vs(float3 position : TEXCOORD0, float3 prevPosition : TEXCOORD1,
                             uint instance : SV_InstanceID) {
    const VelocityInstance inst = moved[uint(draw.info.x) + instance];
    VelocityOut o;
    const float4 world = mul(inst.model, float4(position, 1.0));
    o.position = mul(quenchFrame.viewProj, world);
    o.cur = mul(quenchFrame.viewProjStable, world);
    o.prev = mul(quenchFrame.prevViewProj, mul(inst.prevModel, float4(prevPosition, 1.0)));
    return o;
}
#endif

#if defined(QUENCH_ENTRY_velocity_obj_fs)
float4 velocity_obj_fs(VelocityOut vin) : SV_Target0 { return float4(clipToUv(vin.cur) - clipToUv(vin.prev), 0.0, 1.0); }
#endif

#if defined(QUENCH_ENTRY_velocity_cutout_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);

// Cut-out instances, drawn without a depth target: only where the frame's depth is the instance's own (within 0.1%
// of the distance), so the holes keep the motion of what is seen through them. Reversed depth is near / distance.
float4 velocity_cutout_fs(VelocityOut vin) : SV_Target0 {
    const float d = depthTex.Load(int3(vin.position.xy, 0));
    if (abs(d - vin.position.z) > 0.001 * vin.position.z) discard;
    return float4(clipToUv(vin.cur) - clipToUv(vin.prev), 0.0, 1.0);
}
#endif

#if defined(QUENCH_ENTRY_steady_fs)
Texture2D<float4> current : QUENCH_TEXTURE(0);
SamplerState currentSampler : QUENCH_SAMPLER(0);
Texture2D<float4> meanTex : QUENCH_TEXTURE(1);
SamplerState meanSampler : QUENCH_SAMPLER(1);
Texture2D<float4> trendTex : QUENCH_TEXTURE(2);
SamplerState trendSampler : QUENCH_SAMPLER(2);
Texture2D<float4> velocityTex : QUENCH_TEXTURE(3);
SamplerState velocitySampler : QUENCH_SAMPLER(3);
Texture2D<float> depthTex : QUENCH_TEXTURE(4);
SamplerState depthSampler : QUENCH_SAMPLER(4);

struct SteadyOut {
    float4 color : SV_Target0; // the image for TAA or the upscaler
    float4 mean : SV_Target1;  // rgb: the running mean of the neighbourhood (tone-mapped), a: how far it swings
    float4 trend : SV_Target2; // signed swing, pixel mean, reversed depth and speed in pixels per frame
};

// Where the spacing of slats nears a pixel, the sub-pixel jitter moves a whole patch from their lit sides to their gaps
// and back. The 3 x 3 box that TAA and the upscalers clip their history to moves along, so they show each frame as it
// is. An edge or a thin line changes single pixels and hardly the mean of a neighbourhood. So the mean over 5 x 5
// pixels is followed over the frames, and where it goes to and fro the pixel gets the difference back. A change that
// goes one way (a shadow, a wave, a new surface) has a trend as large as its swing and is left alone.
// post.params x: reset, y: strength.
SteadyOut steady_fs(FullscreenOut vin) {
    const int2 pixel = int2(vin.position.xy);
    const float2 t = post.texel.xy;
    const float3 color = current.Load(int3(pixel, 0)).rgb;
    float3 around = ((float3)(0.0));
    float squares = 0.0, weights = 0.0;
    // 5 x 5 pixels by nine taps between them, the middle ones counting more.
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            const float w = (x == 0 ? 1.0 : 2.0) * (y == 0 ? 1.0 : 2.0);
            const float3 c = tmap(max(current.SampleLevel(currentSampler, vin.uv + float2(x, y) * 1.5 * t, 0).rgb, 0.0));
            const float l = luminance(c);
            around += w * c;
            squares += w * l * l;
            weights += w;
        }
    }
    around /= weights;
    const float level = luminance(around);
    const float spread = sqrt(max(squares / weights - level * level, 0.0));
    SteadyOut o;
    o.color = float4(color, 1.0);
    o.mean = float4(around, 0.0);
    const float own = luminance(tmap(max(color, 0.0)));
    const float2 velocity = velocityTex.Load(int3(pixel, 0)).xy;
    const float depth = depthTex.Load(int3(pixel, 0));
    const float2 motion = abs(velocity * post.texel.zw);
    o.trend = float4(0.0, own, depth, max(motion.x, motion.y));
    const float2 before = vin.uv - velocity;
    if (post.params.x > 0.5 || any(before < 0.0) || any(before > 1.0)) return o;
    // A passing light briefly covers the background. Restart on the newly visible surface
    // before the filter can mistake that bright-dark cycle for a flashing grating. At rest
    // jitter alone can swap a slat for a gap, precisely the change we want to smooth.
    const float4 prior = trendTex.SampleLevel(trendSampler, before, 0);
    const float speed = max(prior.w, o.trend.w);
    if (speed > 0.05 && abs(prior.z - depth) > 0.05 * max(prior.z, depth)) return o;
    // At a waterline the hull and the sea can have the same depth. When the camera
    // follows the hull, the water moves across the image much faster than the hull.
    if (abs(prior.w - o.trend.w) > 0.5 + 0.1 * speed) return o;
    const float4 past = meanTex.SampleLevel(meanSampler, before, 0);
    // Follow at most one jitter cycle. A single motion vector can only carry the
    // 5 x 5 neighbourhood for as long as it takes to cross it. This also bounds
    // trails where glass or water supplies the motion of the layer in front.
    const float share = clamp(speed / 5.0, 0.125, 1.0);
    const float swing = level - luminance(past.rgb);
    o.mean = float4(lerp(past.rgb, around, share), lerp(past.a, abs(swing), share));
    o.trend.xy = lerp(prior.xy, float2(swing, own), share);
    const float oneWay = abs(o.trend.x) / max(o.mean.a, 1e-5);
    const float calm = post.params.y * smoothstep(0.65, 0.3, oneWay) *
                       smoothstep(0.03, 0.09, o.mean.a / max(luminance(o.mean.rgb), 0.02)) *
                       smoothstep(0.2, 0.45, o.mean.a / max(spread, 1e-4)); // not an edge, which differs more in itself
    if (calm > 0.0) {
        // Never by more than the pixel itself is off its mean: beside a bright edge only its neighbours swing.
        const float off = luminance(o.mean.rgb) - level;
        const float mine = saturate((o.trend.y - own) * sign(off) / max(abs(off), 1e-4));
        const float3 steady = clamp(tmap(max(color, 0.0)) + calm * mine * (o.mean.rgb - around), 0.0, 0.999);
        o.color = float4(itmap(steady), 1.0);
    }
    return o;
}
#endif

#if defined(QUENCH_ENTRY_taa_fs)
Texture2D<float4> current : QUENCH_TEXTURE(0);
SamplerState currentSampler : QUENCH_SAMPLER(0);
Texture2D<float4> history : QUENCH_TEXTURE(1);
SamplerState historySampler : QUENCH_SAMPLER(1);
Texture2D<float4> velocityTex : QUENCH_TEXTURE(2);
SamplerState velocitySampler : QUENCH_SAMPLER(2);
Texture2D<float> depthTex : QUENCH_TEXTURE(3);
SamplerState depthSampler : QUENCH_SAMPLER(3);

float3 rgbToYCoCg(float3 c) {
    return float3(dot(c, float3(0.25, 0.5, 0.25)), dot(c, float3(0.5, 0.0, -0.5)), dot(c, float3(-0.25, 0.5, -0.25)));
}
float3 yCoCgToRgb(float3 c) { return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z); }

// Catmull-Rom history fetch with 5 bilinear taps.
float3 historyCatmullRom(float2 uv, float2 size) {
    const float2 sp = uv * size;
    const float2 tc1 = floor(sp - 0.5) + 0.5;
    const float2 fr = sp - tc1;
    const float2 w0 = fr * (-0.5 + fr * (1.0 - 0.5 * fr));
    const float2 w1 = 1.0 + fr * fr * (-2.5 + 1.5 * fr);
    const float2 w2 = fr * (0.5 + fr * (2.0 - 1.5 * fr));
    const float2 w3 = fr * fr * (-0.5 + 0.5 * fr);
    const float2 w12 = w1 + w2;
    const float2 tc0 = (tc1 - 1.0) / size, tc3 = (tc1 + 2.0) / size, tc12 = (tc1 + w2 / w12) / size;
    const float a = w12.x * w0.y, b = w0.x * w12.y, c = w12.x * w12.y, d = w3.x * w12.y, e = w12.x * w3.y;
    const float3 r = history.SampleLevel(historySampler, float2(tc12.x, tc0.y), 0).rgb * a +
                     history.SampleLevel(historySampler, float2(tc0.x, tc12.y), 0).rgb * b +
                     history.SampleLevel(historySampler, tc12, 0).rgb * c +
                     history.SampleLevel(historySampler, float2(tc3.x, tc12.y), 0).rgb * d +
                     history.SampleLevel(historySampler, float2(tc12.x, tc3.y), 0).rgb * e;
    return max(r / (a + b + c + d + e), 0.0);
}

// The jittered current frame blended into the reprojected history, clipped to the variance box of the 3 x 3
// neighbourhood (YCoCg, tone-mapped domain). post.params x: reset, y: normal weight, z: settled edge weight.
float4 taa_fs(FullscreenOut vin) : SV_Target0 {
    const float2 uv = vin.uv;
    const float2 t = post.texel.xy;
    const int2 pixel = int2(vin.position.xy);
    const int2 last = int2(post.texel.zw) - 1;
    // Velocity of the nearest surface in a cross (keeps the edges of moving objects from trailing); reversed depth:
    // the nearest has the largest value.
    int2 best = pixel;
    float nearest = depthTex.Load(int3(pixel, 0));
    float farthest = nearest;
    const int2 offs[4] = {int2(-1, -1), int2(1, -1), int2(-1, 1), int2(1, 1)};
    [unroll] for (int i = 0; i < 4; ++i) {
        const int2 o = clamp(pixel + offs[i], int2(0, 0), last);
        const float d = depthTex.Load(int3(o, 0));
        farthest = min(farthest, d);
        if (d > nearest) {
            nearest = d;
            best = o;
        }
    }
    const float2 vel = velocityTex.Load(int3(best, 0)).xy;
    float3 m1 = ((float3)(0.0)), m2 = ((float3)(0.0));
    float3 center = ((float3)(0.0));
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            const int2 p = clamp(pixel + int2(x, y), int2(0, 0), last);
            const float3 c = rgbToYCoCg(tmap(current.Load(int3(p, 0)).rgb));
            if (x == 0 && y == 0) center = c;
            m1 += c;
            m2 += c * c;
        }
    }
    const float2 huv = uv - vel;
    if (post.params.x > 0.5 || any(huv < 0.0) || any(huv > 1.0)) return float4(itmap(yCoCgToRgb(center)), 1.0);
    const float3 mu = m1 / 9.0;
    const float3 sigma = sqrt(abs(m2 / 9.0 - mu * mu));
    // Motion excludes projection jitter. A stationary sample already sits at the history texel centre.
    const float speed = length(vel / t);
    float3 previous;
    [branch] if (speed == 0.0) previous = history.Load(int3(pixel, 0)).rgb;
    else previous = historyCatmullRom(huv, post.texel.zw);
    float3 h = rgbToYCoCg(tmap(previous));
    // Preserve thin features when the jitter changes their coverage. Restore the tight box on motion.
    // Reserve the longest history for silhouettes. Shading can move across a continuous surface
    // even with zero velocity (for example, specular highlights on waves).
    const float edge = saturate(64.0 * (nearest - farthest) / max(nearest, 1e-8));
    const float still = saturate(1.0 - speed * 4.0) * lerp(0.5, 1.0, edge);
    // At a nearly neutral edge a tiny chroma variance can clip the entire colour toward the mean.
    const float3 he = sigma * lerp(1.1, 2.2, still) + float3(0, 0.1, 0.1) * (sigma.x * still) + 1e-5;
    const float3 dv = (h - mu) / he;
    const float ma = max(abs(dv.x), max(abs(dv.y), abs(dv.z)));
    if (ma > 1.0) h = mu + (h - mu) / ma;
    const float a = lerp(lerp(post.params.y, post.params.z, still), 0.3, saturate(speed / 40.0));
    return float4(max(itmap(yCoCgToRgb(lerp(h, center, a))), 0.0), 1.0);
}
#endif

#if defined(QUENCH_ENTRY_bloom_down_fs) || defined(QUENCH_ENTRY_bloom_up_fs) || defined(QUENCH_ENTRY_tonemap_fs) || \
    defined(QUENCH_ENTRY_fxaa_fs) || defined(QUENCH_ENTRY_eye_fs)
Texture2D<float4> src : QUENCH_TEXTURE(0);
SamplerState srcSampler : QUENCH_SAMPLER(0);
#endif

#if defined(QUENCH_ENTRY_bloom_down_fs)
float3 karisWeight(float3 c) {
    c = finite(c);
    return c / (1.0 + luminance(c));
}

// 13-tap downsample (Jimenez 2014). post.params x: threshold, w: 1 on the first pass (Karis average against
// fireflies, then a soft threshold).
float4 bloom_down_fs(FullscreenOut vin) : SV_Target0 {
    const float2 uv = vin.uv;
    const float2 t = post.texel.xy;
    const float3 a = src.Sample(srcSampler, uv + t * float2(-2, -2)).rgb;
    const float3 b = src.Sample(srcSampler, uv + t * float2(0, -2)).rgb;
    const float3 c = src.Sample(srcSampler, uv + t * float2(2, -2)).rgb;
    const float3 d = src.Sample(srcSampler, uv + t * float2(-1, -1)).rgb;
    const float3 e = src.Sample(srcSampler, uv + t * float2(1, -1)).rgb;
    const float3 f0 = src.Sample(srcSampler, uv + t * float2(-2, 0)).rgb;
    const float3 g = src.Sample(srcSampler, uv).rgb;
    const float3 h = src.Sample(srcSampler, uv + t * float2(2, 0)).rgb;
    const float3 i = src.Sample(srcSampler, uv + t * float2(-1, 1)).rgb;
    const float3 j = src.Sample(srcSampler, uv + t * float2(1, 1)).rgb;
    const float3 k = src.Sample(srcSampler, uv + t * float2(-2, 2)).rgb;
    const float3 l = src.Sample(srcSampler, uv + t * float2(0, 2)).rgb;
    const float3 m = src.Sample(srcSampler, uv + t * float2(2, 2)).rgb;
    float3 col;
    if (post.params.w > 0.5) {
        col = karisWeight((d + e + i + j) * 0.25) * 0.5 + karisWeight((a + b + f0 + g) * 0.25) * 0.125 +
              karisWeight((b + c + g + h) * 0.25) * 0.125 + karisWeight((f0 + g + k + l) * 0.25) * 0.125 +
              karisWeight((g + h + l + m) * 0.25) * 0.125;
        col = col / max(1.0 - luminance(col), 1e-3);
        const float br = max(col.r, max(col.g, col.b));
        const float knee = post.params.x * 0.5;
        float soft = clamp(br - post.params.x + knee, 0.0, 2.0 * knee);
        soft = soft * soft / (4.0 * knee + 1e-4);
        col *= max(soft, br - post.params.x) / max(br, 1e-4);
    } else {
        col = (d + e + i + j) * 0.125 + (a + c + k + m) * 0.03125 + (b + f0 + h + l) * 0.0625 + g * 0.125;
    }
    return float4(col, 1.0);
}
#endif

#if defined(QUENCH_ENTRY_bloom_up_fs)
// 3 x 3 tent upsample, added onto the larger level by blending.
float4 bloom_up_fs(FullscreenOut vin) : SV_Target0 {
    const float2 t = post.texel.xy;
    const float2 uv = vin.uv;
    float3 c = src.Sample(srcSampler, uv).rgb * 4.0;
    c += (src.Sample(srcSampler, uv + float2(-t.x, 0)).rgb + src.Sample(srcSampler, uv + float2(t.x, 0)).rgb +
          src.Sample(srcSampler, uv + float2(0, -t.y)).rgb + src.Sample(srcSampler, uv + float2(0, t.y)).rgb) *
         2.0;
    c += src.Sample(srcSampler, uv + float2(-t.x, -t.y)).rgb + src.Sample(srcSampler, uv + float2(t.x, -t.y)).rgb +
         src.Sample(srcSampler, uv + float2(-t.x, t.y)).rgb + src.Sample(srcSampler, uv + float2(t.x, t.y)).rgb;
    return float4(c / 16.0, 1.0);
}
#endif

// Display values to what the target stores. mode 0: UNORM targets, display values (gamma 2.2) unchanged; 1: sRGB
// targets, linear (the hardware encodes them again); 2: HDR extended linear, the values are linear already.
float3 quenchToTarget(float3 display, float mode) {
    if (mode > 1.5) return display;
    return mode > 0.5 ? pow(saturate(display), ((float3)(2.2))) : display;
}

#if defined(QUENCH_ENTRY_eye_fs)
Texture2D<float4> heldTex : QUENCH_TEXTURE(1);
SamplerState heldSampler : QUENCH_SAMPLER(1);

// The factor for the exposure that the eye adds where the picture is dark as a whole (RenderSettings::eyeAdaptation), one
// texel. post.params x: this frame's share of a rise, y: of a fall (1: no frames before), z: the exposure, w: the
// strength. post.params2 x: the frame's number, y: share of stops above grey to discount in the meter.
// The middle of the picture counts for more than its corners.
static const float kEyeDark = 0.14; // the mean (of logarithms) of an exposed picture below which it counts as dark
static const float kEyeWidest = 2.6;
float4 eye_fs(FullscreenOut vin) : SV_Target0 {
    const float2 shift = frac(float2(0.7548777, 0.5698403) * post.params2.x);
    float sum = 0.0, weights = 0.0;
    [loop] for (int y = 0; y < 14; ++y) {
        [loop] for (int x = 0; x < 24; ++x) {
            const float2 uv = (float2(float(x), float(y)) + shift) / float2(24.0, 14.0);
            const float2 q = uv - 0.5;
            const float w = 1.0 - 1.2 * dot(q, q);
            const float light = luminance(src.SampleLevel(srcSampler, uv, 0.0).rgb) * post.params.z;
            const float level = log2(clamp(light, 0.004, 4.0));
            // Count the window's area even if its brightness is discounted. As it fills the view the lift
            // must vanish. With y = 0 this is the original weighted log average.
            sum += w * (level - post.params2.y * max(0.0, level - log2(kEyeDark)));
            weights += w;
        }
    }
    const float gain = clamp(exp2((log2(kEyeDark) - sum / weights) * post.params.w), 1.0, kEyeWidest);
    if (post.params.y >= 1.0) return float4(gain, gain, gain, 1.0);
    const float held = heldTex.Load(int3(0, 0, 0)).x;
    const float now = lerp(held, gain, gain > held ? post.params.x : post.params.y);
    return float4(now, now, now, 1.0);
}
#endif

#if defined(QUENCH_ENTRY_tonemap_fs)
Texture2D<float4> bloomTex : QUENCH_TEXTURE(1);
SamplerState bloomSampler : QUENCH_SAMPLER(1);
Texture2D<float4> eyeTex : QUENCH_TEXTURE(2); // eye_fs, white without it
SamplerState eyeSampler : QUENCH_SAMPLER(2);

// post.params x: sharpening, y: bloom strength, z: exposure, w: curve (0 ACES, 1 AgX); post.params2 x: vignette,
// y: 1 = write luma to alpha (FXAA follows), z: target mode (quenchToTarget), w: dither; post.params3 (HDR output,
// x > 0): x headroom, y paper white, z and w the knee of the HDR shoulder (scene value, slope).
#if defined(QUENCH_ENTRY_tonemap_far_fs)
Texture2D<float> focusDepth : QUENCH_TEXTURE(3);
SamplerState focusSampler : QUENCH_SAMPLER(3);
// What the water that blows throw up leaves open (SurfRenderer::open). It has no depth of its own.
Texture2D<float> openTex : QUENCH_TEXTURE(4);
SamplerState openSampler : QUENCH_SAMPLER(4);

float farWeight(float d) {
    return smoothstep(0.0, 1.0, post.focus.x / max(d, 1e-10) - post.focus.y);
}

float3 farColour(float2 uv, float3 centre, float amount) {
    // A 3x3 binomial kernel in the HDR image. Read depth at the exact texel we add, including after
    // upscaling. Reject sharper silhouettes and renormalise instead of smearing them over sky.
    const float2 texel = post.texel.xy;
    const float2 origin = (floor(uv / texel) + 0.5) * texel;
    float3 total = centre * 4.0;
    float weights = 4.0;
    [unroll] for (int i = 0; i < 8; ++i) {
        const float x = i % 2 == 0 ? 1.0 : -1.0;
        const float y = i % 4 < 2 ? 1.0 : -1.0;
        const float2 axis = i % 4 < 2 ? float2(x,0) : float2(0,x);
        const float2 offset = i < 4 ? axis : float2(x,y);
        const float2 tap = clamp(origin + texel * offset, 0.5 * texel, 1.0 - 0.5 * texel);
        const float d = focusDepth.Load(int3(tap * post.focus.zw, 0));
        const float weight = (i < 4 ? 2.0 : 1.0) * smoothstep(0.0, amount, farWeight(d)) * openTex.SampleLevel(openSampler, tap, 0.0);
        total += weight * src.SampleLevel(srcSampler, tap, 0).rgb;
        weights += weight;
    }
    return lerp(centre, total / weights, 0.68 * amount);
}

float4 tonemap_far_fs(FullscreenOut vin) : SV_Target0 {
#else
float4 tonemap_fs(FullscreenOut vin) : SV_Target0 {
#endif
    const float2 uv = vin.uv;
    float3 c = src.Sample(srcSampler, uv).rgb;
    float sharpen = post.params.x;
#if defined(QUENCH_ENTRY_tonemap_far_fs)
    // Zero reversed depth is sky. Keep point sources sharp through twilight
    // without changing the filter or sharpening on distant geometry.
    const float depth = focusDepth.Load(int3(uv * post.focus.zw, 0));
    // Water that flies before the scenery stays as sharp as it was drawn.
    const float amount = farWeight(depth) * openTex.SampleLevel(openSampler, uv, 0.0);
    const float blur = depth == 0.0 ? amount * (1.0 - post.sky.x) : amount;
    [branch] if (blur > 0.0) c = farColour(uv, c, blur);
    sharpen *= 1.0 - amount;
#endif
    if (sharpen > 0.0) {
        // Sharpening after TAA (unsharp mask on the 4 neighbours, in the tone-mapped domain).
        const float2 t = post.texel.xy;
        const float3 n = tmap(src.Sample(srcSampler, uv + float2(0, -t.y)).rgb) +
                         tmap(src.Sample(srcSampler, uv + float2(0, t.y)).rgb) +
                         tmap(src.Sample(srcSampler, uv + float2(-t.x, 0)).rgb) +
                         tmap(src.Sample(srcSampler, uv + float2(t.x, 0)).rgb);
        const float3 tc = tmap(c);
        c = itmap(clamp(tc + (tc - n * 0.25) * sharpen, 0.0, 0.999));
    }
    if (post.params.y > 0.0) c += bloomTex.Sample(bloomSampler, uv).rgb * post.params.y;
    // The vignette darkens the scene before the curve, as a lens does: after it, the white point would fall toward the
    // edges and a clipped sun near the top would show darker than the less darkened sky below it.
    const float2 q = uv - 0.5;
    const float3 balance = float3(post.texel.z, 1.0, post.texel.w);
    c *= balance * post.params.z * eyeTex.Load(int3(0, 0, 0)).x * saturate(1.0 - post.params2.x * dot(q, q) * 1.6);
    // Grade in the same scene-linear space for SDR and HDR. Leave the
    // neutral path untouched, including its rounding before dithering.
    if (any(post.grade != 1.0)) {
        const float weight = 0.18 / (0.18 + max(0.0, luminance(c)));
        c *= lerp(float3(1,1,1), post.grade.rgb, weight);
        const float grey = luminance(c);
        c = max(0.0, grey + post.grade.w * (c - grey));
    }
    if (post.params3.x > 0.0) {
        // HDR: linear values, paper white at post.params3.y. FXAA finds edges on display values clipped at paper white.
        const float3 hdr =
            quenchToneMapHdr(c, post.params.w, post.params3.x, post.params3.z, post.params3.w) * post.params3.y;
        const float luma = luminance(pow(saturate(hdr / post.params3.y), ((float3)(1.0 / 2.2))));
        return float4(hdr, post.params2.y > 0.5 ? luma : 1.0);
    }
    float3 display;
    if (post.params.w > 0.5)
        display = agx(c);
    else
        display = pow(aces(c * QUENCH_ACES_PRE_EXPOSURE), ((float3)(1.0 / 2.2)));
    // Dither against banding in the sky.
    display += (hash12(vin.position.xy) - 0.5) / 255.0 * post.params2.w;
    if (post.params2.y > 0.5) return float4(saturate(display), luminance(saturate(display)));
    return float4(quenchToTarget(display, post.params2.z), 1.0);
}
#endif

#if defined(QUENCH_ENTRY_fxaa_fs)
// FXAA (simplified 3.11 "quality" variant with 5 edge steps) on display values with luma in alpha (HDR: linear
// values, luma of the values clipped at paper white). post.params2 z: target mode (quenchToTarget).
float4 fxaa_fs(FullscreenOut vin) : SV_Target0 {
    const float2 uv = vin.uv;
    const float2 t = post.texel.xy;
    const float4 center = src.Sample(srcSampler, uv);
    const float lM = center.a;
    const float lN = src.Sample(srcSampler, uv + float2(0, -t.y)).a, lS = src.Sample(srcSampler, uv + float2(0, t.y)).a;
    const float lE = src.Sample(srcSampler, uv + float2(t.x, 0)).a, lW = src.Sample(srcSampler, uv + float2(-t.x, 0)).a;
    const float lMax = max(lM, max(max(lN, lS), max(lE, lW))), lMin = min(lM, min(min(lN, lS), min(lE, lW)));
    const float range = lMax - lMin;
    if (range < max(0.0312, lMax * 0.125)) return float4(quenchToTarget(center.rgb, post.params2.z), 1.0);
    const float lNW = src.Sample(srcSampler, uv + float2(-t.x, -t.y)).a;
    const float lNE = src.Sample(srcSampler, uv + float2(t.x, -t.y)).a;
    const float lSW = src.Sample(srcSampler, uv + float2(-t.x, t.y)).a;
    const float lSE = src.Sample(srcSampler, uv + float2(t.x, t.y)).a;
    const float edgeH = abs(lNW + lNE - 2.0 * lN) + 2.0 * abs(lW + lE - 2.0 * lM) + abs(lSW + lSE - 2.0 * lS);
    const float edgeV = abs(lNW + lSW - 2.0 * lW) + 2.0 * abs(lN + lS - 2.0 * lM) + abs(lNE + lSE - 2.0 * lE);
    const bool horizontal = edgeH >= edgeV;
    const float l1 = horizontal ? lN : lW, l2 = horizontal ? lS : lE;
    const float g1 = abs(l1 - lM), g2 = abs(l2 - lM);
    const bool steep1 = g1 >= g2;
    float stepLen = horizontal ? t.y : t.x;
    float lLocal;
    if (steep1) {
        stepLen = -stepLen;
        lLocal = 0.5 * (l1 + lM);
    } else {
        lLocal = 0.5 * (l2 + lM);
    }
    const float gScaled = 0.25 * max(g1, g2);
    float2 cuv = uv;
    if (horizontal)
        cuv.y += stepLen * 0.5;
    else
        cuv.x += stepLen * 0.5;
    const float2 off = horizontal ? float2(t.x, 0) : float2(0, t.y);
    float2 uv1 = cuv - off, uv2 = cuv + off;
    float e1 = src.Sample(srcSampler, uv1).a - lLocal, e2 = src.Sample(srcSampler, uv2).a - lLocal;
    bool d1 = abs(e1) >= gScaled, d2 = abs(e2) >= gScaled;
    const float steps[5] = {1.5, 2.0, 2.0, 4.0, 8.0};
    for (int i = 0; i < 5 && !(d1 && d2); ++i) {
        if (!d1) {
            uv1 -= off * steps[i];
            e1 = src.Sample(srcSampler, uv1).a - lLocal;
            d1 = abs(e1) >= gScaled;
        }
        if (!d2) {
            uv2 += off * steps[i];
            e2 = src.Sample(srcSampler, uv2).a - lLocal;
            d2 = abs(e2) >= gScaled;
        }
    }
    const float dist1 = horizontal ? uv.x - uv1.x : uv.y - uv1.y;
    const float dist2 = horizontal ? uv2.x - uv.x : uv2.y - uv.y;
    const bool closer1 = dist1 < dist2;
    const float dmin = min(dist1, dist2);
    const float edgeLen = dist1 + dist2;
    const bool correct = ((closer1 ? e1 : e2) < 0.0) != (lM < lLocal);
    float pixelOffset = correct ? -dmin / edgeLen + 0.5 : 0.0;
    // Sub-pixel aliasing.
    const float lAvg = (2.0 * (lN + lS + lE + lW) + lNW + lNE + lSW + lSE) / 12.0;
    const float sub = saturate(abs(lAvg - lM) / range);
    const float sub2 = (-2.0 * sub + 3.0) * sub * sub;
    pixelOffset = max(pixelOffset, sub2 * sub2 * 0.75);
    float2 fuv = uv;
    if (horizontal)
        fuv.y += pixelOffset * stepLen;
    else
        fuv.x += pixelOffset * stepLen;
    return float4(quenchToTarget(src.Sample(srcSampler, fuv).rgb, post.params2.z), 1.0);
}
#endif
