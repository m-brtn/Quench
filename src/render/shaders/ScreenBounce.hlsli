// Near-field diffuse light. Integrate the projected solid angle of the *new* part of a slice
// at each step. A surface can hide the sky only once per direction. The color of that arc comes
// from the preceding HDR image, before post and UI. Directions without evidence use the long-range
// solution in Surface.hlsli. Both the screen and hybrid modes work without an extra G-buffer.
// Finite intervals after Therrien, Levesque and Gilet, "Screen Space Indirect Lighting with
// Visibility Bitmask" (2023). Here each bit covers the same cosine-weighted area in its slice.
#if defined(QUENCH_ENTRY_ss_bounce_fs) || defined(QUENCH_ENTRY_ss_bounce_resolve_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);

// Derive the geometric normal on the same side of each edge as the receiver. The unnormalized
// differences use pixel offsets from the center to avoid cancellation at distance.
float3 bounceNormal(int2 p, float d, float3 P) {
    const int2 last = int2(quenchFrame.screen.xy) - 1;
    const float r = depthTex.Load(int3(min(p + int2(1, 0), last), 0)) - d;
    const float l = d - depthTex.Load(int3(max(p - int2(1, 0), 0), 0));
    const float b = depthTex.Load(int3(min(p + int2(0, 1), last), 0)) - d;
    const float t = d - depthTex.Load(int3(max(p - int2(0, 1), 0), 0));
    const float3 dx = ss.rayX.xyz - P * (abs(r) < abs(l) ? r : l);
    const float3 dy = ss.rayY.xyz - P * (abs(b) < abs(t) ? b : t);
    const float3 n = cross(dy, dx);
    return n * rsqrt(max(dot(n, n), 1e-30));
}
#endif

#if defined(QUENCH_ENTRY_ss_bounce_fs)
Texture2D<float4> radianceTex : QUENCH_TEXTURE(1);
SamplerState radianceSampler : QUENCH_SAMPLER(1);
Texture2D<float4> lastGeometry : QUENCH_TEXTURE(2);
SamplerState geometrySampler : QUENCH_SAMPLER(2);
Texture2D<float4> lastBounce : QUENCH_TEXTURE(3);
SamplerState bounceSampler : QUENCH_SAMPLER(3);

struct GatherOut {
    float4 light : SV_Target0; // integral of incoming radiance / pi, and covered fraction
    float4 guide : SV_Target1; // world normal, linear view depth
};

// Antiderivative of the projected cosine about V at c = cos(theta).
// Integral (nv*c + nt*sqrt(1-c*c)) dc, with nt along the current slice, orthogonal to V.
float bounceArc(float c, float nv, float nt) {
    const float s = sqrt(saturate(1.0 - c * c));
    return 0.5 * (nv * c * c + nt * (asin(clamp(c, -1.0, 1.0)) + c * s));
}

float3 bouncePrevious(float3 P) {
    const float4 q = mul(ss.bounceViewProj, float4(P, 1.0));
    return float3((0.5 + float2(0.5, -0.5) * q.xy / max(q.w, 1e-6)) * quenchFrame.screen.xy, q.w);
}

// Recover the lighting of the hit surface only when it was visible from the previous eye and faces
// the receiver. Rejecting a back face must not admit light shining from behind a thin wall.
float4 bounceHit(float3 X, float3 L, float portion) {
    const float3 q = bouncePrevious(X);
    const float2 edge = min(q.xy, quenchFrame.screen.xy - q.xy);
    if (q.z <= 0.0 || min(edge.x, edge.y) <= 0.0) return 0.0;
    const int2 cell = min(int2((q.xy + 0.5) * 0.5), (int2(quenchFrame.screen.xy) - 1) / 2);
    const float4 guide = lastGeometry.Load(int3(cell, 0));
    const float error = abs(q.z - guide.w) / max(0.016 * q.z, 0.005);
    if (guide.w <= 0.0 || error >= 1.0) return 0.0;
    const float confidence = saturate(2.0 - 2.0 * error) * saturate(min(edge.x, edge.y) * 0.15);
    const float returnLight = saturate(-dot(mul((float3x3)ss.bounceTransform, L), guide.xyz) * 5.0);
    float3 c = max(radianceTex.SampleLevel(radianceSampler, q.xy * quenchFrame.screen.zw, 0.0).rgb, 0.0);
    // Do not feed the full energy of a specular firefly back through the diffuse solution.
    c *= 6.0 / max(6.0, max(c.x, max(c.y, c.z)));
    return float4(c * returnLight, 1.0) * (portion * confidence);
}

float4 bounceGather(int2 h, int2 p, float d, float3 P, float3 N) {
    const float fade = saturate(5.0 - 5.0 * quenchFrame.rayLighting.z * length(P));
    if (fade <= 0.0) return 0.0;
    const float3 V = normalize(-P);
    const float nv = saturate(dot(N, V));
    const float radius = ss.bounce.x;
    const float px = length(ss.rayX.xyz) / d;
    const float reach = min(radius / px, quenchFrame.screen.y * 0.48);
    if (reach < 3.0) return 0.0;
    // Rotate the slices and jitter the spacing over a small interleaved pattern. Fixed sequence
    // restart on a cut, including on renderers with no TAA.
    const float index = float(h.x & 3) + 4.0 * float(h.y & 3);
    const float2 u = frac(index * float2(0.618034, 0.414214) + ss.bounce.y * float2(0.754878, 0.569840));
    const int slices = 2;
    const int steps = 6;
    float4 sum = 0.0;
    [loop] for (int slice = 0; slice < slices; ++slice) {
        const float phi = (float(slice) + u.x) * (3.14159265 / float(slices));
        const float2 dir = float2(cos(phi), sin(phi));
        const float3 plane = dir.x * ss.rayX.xyz + dir.y * ss.rayY.xyz;
        const float3 tangent = normalize(plane - dot(plane, V) * V);
        [unroll] for (int side = 0; side < 2; ++side) {
            const float signDir = side == 0 ? 1.0 : -1.0;
            const float nt = dot(N, tangent) * signDir;
            const float tangentCos = -nt * rsqrt(max(nv * nv + nt * nt, 1e-6));
            const float base = bounceArc(tangentCos, nv, nt);
            const float full = max(0.0001, bounceArc(1.0, nv, nt) - base);
            const float quantize = 31.0 / full;
            uint covered = 0u;
            [loop] for (int step = 0; step < steps; ++step) {
                const float f = (float(step) + u.y + 0.25) / float(steps);
                const int2 sampleAt = p + int2(round(dir * signDir * (1.7 + f * f * reach)));
                if (any(sampleAt < 0) || any(sampleAt >= int2(quenchFrame.screen.xy))) break;
                const float depth = depthTex.Load(int3(sampleAt, 0));
                if (depth <= 0.0) continue;
                const float3 X = ssViewAt(float2(sampleAt) + 0.5, depth);
                const float3 delta = X - P;
                const float dist2 = dot(delta, delta);
                if (dist2 > radius * radius) continue;
                const float3 L = delta * rsqrt(max(dist2, 1e-12));
                const float c = dot(L, V);
                if (c <= tangentCos + 0.001) continue;
                // Give a screen sample finite thickness. Seeing an armrest must leave the background
                // below it open. Thirty-one bins avoid a shift by the register width even at the pole.
                const float thickness = min(radius * 0.19, 0.085 + 0.13 * sqrt(dist2));
                const float3 rear = delta - V * thickness;
                const float back = max(tangentCos, dot(rear, V) * rsqrt(max(dot(rear, rear), 1e-10)));
                const uint lo = uint(clamp((bounceArc(back, nv, nt) - base) * quantize + u.x, 0.0, 31.0));
                const uint hi = uint(clamp((bounceArc(c, nv, nt) - base) * quantize + u.x, 0.0, 31.0));
                if (hi <= lo) continue;
                const uint arc = (1u << hi) - (1u << lo);
                const uint fresh = arc & ~covered;
                if (fresh == 0u) continue;
                covered |= arc;
                const float falloff = saturate((1.0 - dist2 / (radius * radius)) * 1.45);
                const float share = float(countbits(fresh)) * (full * (1.0 / 31.0)) * falloff;
                sum += bounceHit(X, L, share);
            }
        }
    }
    // Azimuthal step pi / slices divided by pi. Incoming light stays strictly below unity gain,
    // including between parallel white walls when many frames of the solution feed one another.
    return sum * (0.88 * fade * saturate((reach - 3.0) * 0.125) / max(float(slices), sum.a));
}

// Normal- and depth-tested bilinear history. The tests apply before the interpolation, so a newly
// uncovered pixel does not borrow a bright emitter or a shadow from the foreground.
float4 bounceFilter(float4 current, float3 P, float3 N) {
    if (ss.bounce.z < 2.0) return current;
    const float3 q = bouncePrevious(P);
    if (q.z <= 0.0 || any(q.xy <= 0.0) || any(q.xy >= quenchFrame.screen.xy)) return current;
    const float3 previousNormal = mul((float3x3)ss.bounceTransform, N);
    const float2 coord = (q.xy - 0.5) * 0.5;
    const int2 b = int2(floor(coord));
    const float2 fracAt = frac(coord);
    const int2 last = (int2(quenchFrame.screen.xy) - 1) / 2;
    float4 total = 0.0;
    float weight = 0.0;
    [unroll] for (int j = 0; j < 4; ++j) {
        const int2 offset = int2(j % 2, j / 2);
        const int2 at = clamp(b + offset, 0, last);
        const float4 g = lastGeometry.Load(int3(at, 0));
        const float2 f = 1.0 - abs(fracAt - float2(offset));
        const float dz = abs(g.w - q.z) / max(q.z * 0.016, 0.005);
        const float w = f.x * f.y * saturate(2.0 - dz * 2.0) * saturate(8.0 * dot(g.xyz, previousNormal) - 6.6);
        total += lastBounce.Load(int3(at, 0)) * w;
        weight += w;
    }
    const float4 old = total / max(weight, 1e-6);
    const float history = min(0.865, 1.0 - 1.0 / max(ss.bounce.w, 1.0));
    return lerp(current, old, history * saturate(weight * 1.6));
}

GatherOut ss_bounce_fs(FullscreenOut vin) {
    const int2 h = int2(vin.position.xy);
    const int2 p = h * 2;
    const float d = depthTex.Load(int3(p, 0));
    GatherOut result;
    result.light = 0.0;
    result.guide = 0.0;
    if (d <= 0.0) return result;
    const float3 P = ssViewAt(float2(p) + 0.5, d);
    const float3 N = bounceNormal(p, d, P);
    result.guide = float4(N, min(quenchFrame.cameraFwd.w / d, 65000.0));
    if (ss.bounce.z > 0.0) result.light = bounceFilter(bounceGather(h, p, d, P, N), P, N);
    return result;
}
#endif

#if defined(QUENCH_ENTRY_ss_bounce_resolve_fs)
Texture2D<float4> geometry : QUENCH_TEXTURE(1);
SamplerState geometrySampler : QUENCH_SAMPLER(1);
Texture2D<float4> gather : QUENCH_TEXTURE(2);
SamplerState gatherSampler : QUENCH_SAMPLER(2);

float4 ss_bounce_resolve_fs(FullscreenOut vin) : SV_Target0 {
    const int2 p = int2(vin.position.xy);
    const float d = depthTex.Load(int3(p, 0));
    if (d <= 0.0) return 0.0;
    const float3 P = ssViewAt(float2(p) + 0.5, d);
    const float3 N = bounceNormal(p, d, P);
    const int2 last = (int2(quenchFrame.screen.xy) - 1) / 2;
    const float z = quenchFrame.cameraFwd.w / d;
    float4 sum = 0.0;
    float weight = 0.0;
    [unroll] for (int k = 0; k < 9; ++k) {
        const int2 at = clamp(p / 2 + int2(k % 3, k / 3) - 1, 0, last);
        const float4 g = geometry.Load(int3(at, 0));
        const float2 offset = float2(2 * at - p);
        const float3 delta = (offset.x * ss.rayX.xyz + offset.y * ss.rayY.xyz) / d;
        const float plane = abs(dot(N, delta + P * ((g.w - z) / max(z, 1e-5))));
        // Separable quadratic B-spline at full-pixel phases. Odd pixels halfway between
        // samples get an even pair, with zero weight at the unmatched third sample.
        const float2 a = max(3.0 - abs(offset), 0.0);
        const float2 kernel = min(a * a, 6.0) * 0.125;
        const float w = saturate(6.0 * dot(g.xyz, N) - 4.9) * saturate(1.0 - plane / max(0.002, z * 0.004)) *
                        kernel.x * kernel.y;
        sum += gather.Load(int3(at, 0)) * w;
        weight += w;
    }
    return sum * (1.0 / max(weight, 0.3));
}
#endif
