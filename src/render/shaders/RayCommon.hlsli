#ifndef QUENCH_RAY_COMMON_HLSLI
#define QUENCH_RAY_COMMON_HLSLI

// Helpers of the renderer's ray-traced and denoising passes: positions and normals from the prepass depth, and
// random numbers per pixel and frame.

#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"
#include "quench/SceneUniforms.h"

// World position of a pixel center at a depth (reversed: near 1, far 0).
float3 rtWorldAt(float2 pixel, float depth) {
    const float2 uv = pixel * quenchFrame.screen.zw;
    const float4 w = mul(quenchFrame.invViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0));
    return w.xyz / w.w;
}

// A distance-only bias can lift the receiving point clear over its caster with a long lens.
// Follow the pixel footprint, leaving room for float arithmetic several km from the origin.
float rtSurfaceBias(float3 P, float depth) {
    const float3 a = abs(P);
    const float precision = max(0.0005, 9.54e-7 * max(a.x, max(a.y, a.z)));
    return max(precision, min(0.002 * depth, 0.25 * quenchPixelWidth(depth)));
}

// The normal of the surface at pixel p from the depth: the smaller difference on each axis keeps edges from bending
// it; turned toward the camera.
float3 rtDepthNormal(Texture2D<float> depthTex, int2 p, float3 P) {
    const int2 last = int2(quenchFrame.screen.xy) - 1;
    const int2 pr = min(p + int2(1, 0), last), pl = max(p - int2(1, 0), int2(0, 0));
    const int2 pd = min(p + int2(0, 1), last), pu = max(p - int2(0, 1), int2(0, 0));
    const float3 R = rtWorldAt(float2(pr) + 0.5, depthTex.Load(int3(pr, 0))) - P;
    const float3 L = P - rtWorldAt(float2(pl) + 0.5, depthTex.Load(int3(pl, 0)));
    const float3 D = rtWorldAt(float2(pd) + 0.5, depthTex.Load(int3(pd, 0))) - P;
    const float3 U = P - rtWorldAt(float2(pu) + 0.5, depthTex.Load(int3(pu, 0)));
    // At the border one neighbour is the pixel itself: a difference of nothing, which is not the smaller one.
    const bool right = pr.x != p.x && (pl.x == p.x || dot(R, R) < dot(L, L));
    const bool down = pd.y != p.y && (pu.y == p.y || dot(D, D) < dot(U, U));
    const float3 dx = right ? R : L;
    const float3 dy = down ? D : U;
    float3 N = normalize(cross(dy, dx));
    if (dot(N, quenchFrame.cameraPos.xyz - P) < 0.0) N = -N;
    return N;
}

// View distance of a reversed depth (the projection is infinite: near / depth).
float rtViewDepth(float depth) { return quenchFrame.cameraFwd.w / max(depth, 1e-8); }

// Where the previous frame's image shows the surface of a pixel (its centre and depth), by the motion vectors (this
// frame's uv minus the previous frame's); false where it did not: off the screen, or another surface in front. The
// tolerance is relative to the view depth. Motion vectors have no depth, so the surface may be as far away as the
// previous frame saw it from where it is now (a scene that stands) or as far as it is now (one that moves with the
// camera, like the cabin of a boat around it).
bool rtPreviousUv(Texture2D<float4> motion, Texture2D<float> previousDepth, SamplerState previousSampler, float2 pixel,
                  float depth, float tolerance, out float2 previousUv) {
    previousUv = pixel * quenchFrame.screen.zw - motion.Load(int3(int2(pixel), 0)).xy;
    if (any(previousUv < 0.0) || any(previousUv > 1.0)) return false;
    const float before = previousDepth.SampleLevel(previousSampler, previousUv, 0.0);
    if (before <= 0.0) return false;
    const float seen = rtViewDepth(before);
    const float standing = mul(quenchFrame.prevViewProj, float4(rtWorldAt(pixel, depth), 1.0)).w;
    const float2 expected = float2(standing, rtViewDepth(depth));
    return any(abs(seen - expected) <= tolerance * expected);
}

// A random number in [0, 1) per seed (PCG hash).
uint rtHash(uint v) {
    const uint state = v * 747796405u + 2891336453u;
    const uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}
float rtRandom(inout uint seed) {
    seed = rtHash(seed);
    return float(seed >> 8) * (1.0 / 16777216.0);
}
uint rtSeed(uint2 pixel, uint frame, uint salt) { return rtHash(pixel.x + rtHash(pixel.y + rtHash(frame ^ salt))); }

// A unit vector perpendicular to n.
float3 rtPerpendicular(float3 n) {
    return abs(n.y) < 0.99 ? normalize(cross(n, float3(0.0, 1.0, 0.0))) : normalize(cross(n, float3(1.0, 0.0, 0.0)));
}

// A cosine-weighted direction around N.
float3 rtCosineDirection(float3 N, float2 u) {
    const float3 T = rtPerpendicular(N);
    const float3 B = cross(N, T);
    const float r = sqrt(u.x);
    const float a = 6.2831853 * u.y;
    return normalize(T * (r * cos(a)) + B * (r * sin(a)) + N * sqrt(max(1.0 - u.x, 0.0)));
}

// A GGX microfacet normal seen from V (visible normals, Heitz 2018) around N for roughness alpha = roughness^2.
float3 rtGgxVisibleNormal(float3 N, float3 V, float alpha, float2 u) {
    const float3 T = rtPerpendicular(N);
    const float3 B = cross(N, T);
    const float3 v = normalize(float3(dot(V, T) * alpha, dot(V, B) * alpha, max(dot(V, N), 1e-4)));
    const float lensq = v.x * v.x + v.y * v.y;
    const float3 t1 = lensq > 0.0 ? float3(-v.y, v.x, 0.0) * rsqrt(lensq) : float3(1.0, 0.0, 0.0);
    const float3 t2 = cross(v, t1);
    const float r = sqrt(u.x);
    const float phi = 6.2831853 * u.y;
    const float p1 = r * cos(phi);
    const float s = 0.5 * (1.0 + v.z);
    const float p2 = (1.0 - s) * sqrt(max(1.0 - p1 * p1, 0.0)) + s * r * sin(phi);
    const float3 h = p1 * t1 + p2 * t2 + sqrt(max(1.0 - p1 * p1 - p2 * p2, 0.0)) * v;
    const float3 m = normalize(float3(alpha * h.x, alpha * h.y, max(h.z, 1e-6)));
    return normalize(T * m.x + B * m.y + N * m.z);
}

// Whether a point (world) is in a lamp that draws its own image in surfaces (LightUniforms::lamps: its centre and
// the radius of its glowing shape, twice its emitting sphere's). A reflection ray that ends there would bring that
// image a second time, as a few bright rays among many dark ones.
bool rtInLamp(float4 lamp, float3 world) {
    const float3 d = world - lamp.xyz;
    return dot(d, d) < lamp.w * lamp.w;
}

// The area an area light is sampled over from P: the whole rect or disk, the half of a tube that faces P.
float rtAreaOf(LocalLight light) {
    const int type = int(light.color.w);
    if (type == QUENCH_LIGHT_RECT) return 4.0 * light.cone.x * light.cone.z;
    if (type == QUENCH_LIGHT_DISK) return QUENCH_PI * light.cone.x * light.cone.x;
    return QUENCH_PI * light.cone.z * 2.0 * light.cone.x;
}

// A point of an area light's shape seen from P, uniform over rtAreaOf, and the shape's normal there (toward P's side
// for two-sided lights; a one-sided light seen from behind gives a normal facing away from P).
float3 rtAreaPoint(LocalLight light, float3 P, inout uint seed, out float3 normal) {
    const int type = int(light.color.w);
    const float3 c = light.positionRange.xyz;
    const float3 t = light.shape.xyz;
    const float u1 = rtRandom(seed), u2 = rtRandom(seed);
    if (type == QUENCH_LIGHT_TUBE) {
        const float3 q = P - c;
        float3 n0 = q - t * dot(q, t);
        n0 = dot(n0, n0) > 1e-10 ? normalize(n0) : rtPerpendicular(t);
        const float a = QUENCH_PI * (u2 - 0.5);
        normal = n0 * cos(a) + cross(t, n0) * sin(a);
        return c + t * ((u1 * 2.0 - 1.0) * light.cone.x) + normal * light.cone.z;
    }
    normal = light.direction.xyz;
    if (light.direction.w > 0.5 && dot(P - c, normal) < 0.0) normal = -normal;
    const float3 b = cross(light.direction.xyz, t);
    if (type == QUENCH_LIGHT_RECT)
        return c + t * ((u1 * 2.0 - 1.0) * light.cone.x) + b * ((u2 * 2.0 - 1.0) * light.cone.z);
    const float r = sqrt(u1) * light.cone.x;
    const float a = 6.2831853 * u2;
    return c + (t * cos(a) + b * sin(a)) * r;
}

// The same for an anisotropic lobe: alpha.x along T, alpha.y along B (a unit frame around N).
float3 rtGgxVisibleNormalAnisotropic(float3 N, float3 T, float3 B, float3 V, float2 alpha, float2 u) {
    const float3 v = normalize(float3(dot(V, T) * alpha.x, dot(V, B) * alpha.y, max(dot(V, N), 1e-4)));
    const float lensq = v.x * v.x + v.y * v.y;
    const float3 t1 = lensq > 0.0 ? float3(-v.y, v.x, 0.0) * rsqrt(lensq) : float3(1.0, 0.0, 0.0);
    const float3 t2 = cross(v, t1);
    const float r = sqrt(u.x);
    const float phi = 6.2831853 * u.y;
    const float p1 = r * cos(phi);
    const float s = 0.5 * (1.0 + v.z);
    const float p2 = (1.0 - s) * sqrt(max(1.0 - p1 * p1, 0.0)) + s * r * sin(phi);
    const float3 h = p1 * t1 + p2 * t2 + sqrt(max(1.0 - p1 * p1 - p2 * p2, 0.0)) * v;
    const float3 m = normalize(float3(alpha.x * h.x, alpha.y * h.y, max(h.z, 1e-6)));
    return normalize(T * m.x + B * m.y + N * m.z);
}

#endif
