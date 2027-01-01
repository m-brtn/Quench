#ifndef QUENCH_WATER_SURF_HLSLI
#define QUENCH_WATER_SURF_HLSLI

// Surf on steep shores (docs/water.md, "Surf on rocks and walls"): what the sea does where rock, rubble or a wall
// stands in it. water.hlsl includes it behind its bed helpers; the numbers are estimates fitted to photographs unless
// a source stands beside them.

// What the bed map knows of a shore at a world xz while the scene has surf (WaterDrawUniforms::surf). x: the depth (m),
// y: the depth that the waves feel (m; deep water close by lets them come up to the stone as they are), z: the way to
// the waterline (m, negative on land, at most QUENCH_WATER_SHORE_FAR), w: how steep the shore is (0 a beach .. 1).
float4 waterShoreAt(Texture2DArray<float4> map, SamplerState mapSampler, float2 xz) {
    const float deep = QUENCH_WATER_BED_RANGE - QUENCH_WATER_BED_ABOVE;
    float4 shore = float4(deep, deep, QUENCH_WATER_SHORE_FAR, 0.0);
    for (int layer = QUENCH_WATER_BED_SHORES - 1; layer >= 0; --layer) {
        const float4 place = wd.bed[layer];
        const float2 uv = (xz - place.xy) * place.z + 0.5;
        const float2 edge = min(uv, 1.0 - uv);
        const float inside = place.z > 0.0 ? saturate(min(edge.x, edge.y) * 16.0) : 0.0;
        [branch] if (inside > 0.0) {
            shore = lerp(shore, map.SampleLevel(mapSampler, float3(uv, float(layer)), 0.0), inside);
        }
    }
    return shore;
}

// The waves over a steep foot are those of the deep water before it.
float waterFeels(float4 shore) { return lerp(shore.x, max(shore.x, shore.y), shore.w); }

// What a steep face makes of the waves that reach it. They stand up at it, for it sends a part of them back, and their
// water cannot go through it. Inland they end within the reach of a high one, so that a low rock or a quay is washed
// over and the ground behind it stays dry. x: times their height, y: times their way across.
float2 waterFaceAt(float4 shore) {
    const float reach = clamp(0.7 + 1.5 * waterTall, 0.7, 6.0);
    const float inland = lerp(1.0, 1.0 - smoothstep(0.3 * reach, reach, -shore.z), shore.w);
    const float band = clamp(2.2 * waterTall, 1.0, 7.0);
    const float near = shore.w * exp(-shore.z * shore.z / (band * band));
    return float2(inland * (1.0 + wd.surf.y * near), inland * (1.0 - 0.7 * near));
}

// What water that runs inland over stone has lost of its height there (m): on a flat quay this ends its way, a cliff
// hardly knows of it. Uneven, so that it ends in tongues.
float waterInlandLoss(float4 shore, float2 xz) {
    return max(-shore.z, 0.0) * (0.06 + 0.20 * valueNoise(xz * 0.47) + 0.10 * valueNoise(xz * 1.9));
}

// The way from the shore to the open water at a place (world xz, unit; 0 far from any shore).
float2 waterSeaward(Texture2DArray<float4> map, SamplerState mapSampler, float2 xz, float span) {
    const float2 e = float2(span, 0.0);
    const float2 d = float2(waterShoreAt(map, mapSampler, xz + e.xy).z - waterShoreAt(map, mapSampler, xz - e.xy).z,
                            waterShoreAt(map, mapSampler, xz + e.yx).z - waterShoreAt(map, mapSampler, xz - e.yx).z);
    const float length_ = length(d);
    return length_ > 1e-3 ? d / length_ * saturate(length_ / span) : float2(0.0, 0.0);
}

// How much of the sea runs at a shore that faces `away`: all of it where it comes head on, a third on the side it
// leaves (waves bend round a rock).
float waterExposed(float2 away) { return lerp(0.34, 1.0, smoothstep(-0.55, 0.45, -dot(away, wd.basin.yz))); }

// The white water that lies before a steep shore on average (0..1), where the sea stands `tall` m high: a ragged
// collar, here wide and there gone, that turns within tens of seconds. `xz` is the water's place.
float waterCollar(float4 shore, float tall, float2 xz, float time) {
    const float uneven = 0.62 * valueNoise(xz * 0.13 + float2(0.023 * time, 3.1)) +
                         0.38 * valueNoise(xz * 0.41 + float2(7.7, -0.041 * time));
    const float wide =
        0.20 + tall * (0.45 + 6.5 * uneven * uneven * uneven + 0.8 * uneven) * (1.0 + 0.6 * smoothstep(2.0, 5.0, tall));
    const float off = max(shore.z, 0.0) / wide;
    const float strong = smoothstep(0.05, 1.5, tall);
    return shore.w * sqrt(strong) * exp(-off * sqrt(off)) * (0.62 + 0.48 * strong);
}

// Where the surf map holds a place of the water at rest: its uv (xy) and how much of it shows there (z).
float3 waterSurfPlace(float2 rest) {
    const float2 uv = (rest - wd.surfMap.xy) * wd.surfMap.z + 0.5;
    const float2 rim = min(uv, 1.0 - uv);
    return float3(uv, wd.surfMap.z > 0.0 ? smoothstep(0.0, 0.14, min(rim.x, rim.y)) : 0.0);
}

// Threads of white water, drawn out along `flow` (unit) and carried along it at `speed` m/s: a noise smeared along the
// way the water runs. Two turns of it take over from each other, so that it runs on without ever being torn.
// About 0.5 on average, 0..1.
float waterThreads(float2 at, float2 flow, float speed, float fine, float time) {
    const float turn = 1.9;
    float sum = 0.0;
    [unroll] for (int k = 0; k < 2; ++k) {
        const float s = time / turn + 0.5 * float(k);
        const float phase = frac(s), round_ = floor(s);
        const float2 p = at - flow * (speed * turn * (phase - 0.5)) + float2(3.71, 5.13) * fmod(round_, 64.0) +
                         float2(19.3, 7.9) * float(k);
        float v = 0.0;
        [unroll] for (int j = -2; j <= 2; ++j) v += valueNoise((p + flow * (0.95 * float(j) / fine)) * fine);
        sum += v * 0.2 * (1.0 - abs(2.0 * phase - 1.0));
    }
    return saturate(0.5 + 2.1 * (sum - 0.5));
}

#endif
