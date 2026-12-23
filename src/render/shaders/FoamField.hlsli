// The shapes foam is made of, for the sea (water.hlsl) and the sheets off a bow (bow_spray.hlsl).
#ifndef QUENCH_FOAM_FIELD_HLSLI
#define QUENCH_FOAM_FIELD_HLSLI

float2 waterHash2(float2 p) {
    const float3 q = frac(float3(p.x, p.y, p.x) * float3(0.1031, 0.1030, 0.0973));
    const float3 r = q + dot(q, q.yzx + 33.33);
    return frac((r.xx + r.yz) * r.zy);
}

// Bubbles: points scattered one per unit cell, each the middle of a bubble of its own size. How far a place is from
// the nearest bubble's middle, in that bubble's radii: under 1 inside a bubble, more in the skin between bubbles
// (where bubbles overlap there is no skin: the foam between them has burst).
float waterBubbles(float2 p) {
    const float2 cell = floor(p);
    const float2 f = p - cell;
    float nearest = 64.0;
    for (int j = -1; j <= 1; ++j) {
        for (int k = -1; k <= 1; ++k) {
            const float2 o = float2(float(k), float(j));
            const float2 h = waterHash2(cell + o);
            const float2 d = o + h - f;
            const float size = 0.34 + 0.6 * frac(h.x * 13.7 + h.y * 5.3);
            nearest = min(nearest, dot(d, d) / (size * size));
        }
    }
    return sqrt(nearest);
}

// Heaps of froth: a round top over each of the points scattered one per unit cell, melting into each other where they
// meet. xy: the slope per unit of `p`; z: the height, about 0 between the heaps to 1 on a top.
float3 waterHeaps(float2 p) {
    const float2 cell = floor(p);
    const float2 f = p - cell;
    float4 sum = float4(0.0, 0.0, 0.0, 1.0);
    for (int j = -1; j <= 1; ++j) {
        for (int k = -1; k <= 1; ++k) {
            const float2 o = float2(float(k), float(j));
            const float2 h = waterHash2(cell + o);
            const float2 d = o + h - f;
            const float size = 0.62 + 0.55 * frac(h.x * 13.7 + h.y * 5.3);
            const float high = saturate(1.0 - dot(d, d) / (size * size));
            const float weight = exp2(6.5 * high) - 1.0;
            sum += float4(2.0 * d / (size * size), high, 1.0) * weight;
        }
    }
    return sum.xyz / sum.w;
}

// Gradient noise about -0.7 to 0.7 with a mean of 0. Unlike value noise it leaves no squares in a net of lines.
float waterCurls(float2 p) {
    const float2 cell = floor(p);
    const float2 f = p - cell;
    const float2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float4 n;
    [unroll] for (int k = 0; k < 4; ++k) {
        const float2 o = float2(float(k & 1), float(k >> 1));
        const float turn = 6.2831853 * waterHash2(cell + o).x;
        n[k] = dot(float2(cos(turn), sin(turn)), f - o);
    }
    return lerp(lerp(n.x, n.y, u.x), lerp(n.z, n.w, u.x), u.y);
}

// How much of the water bubbles `size` times as large as those of waterBubbles leave between them (a fit).
float waterBetween(float size) {
    const float s = size * size;
    return exp(-s * (1.504 + 0.427 * s));
}

#endif
