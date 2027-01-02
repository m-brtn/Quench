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

// Whether a steep shore is a wall (1) or a slope of stones (0): by its slope at the waterline, or before it by the way to
// it. A wall in three metres of water reads 0.85 there, rubble of 1 to 1.5 reads 0.65.
float waterUpright(float4 shore) {
    const float bend = 2.0 * sqrt(QUENCH_WATER_SHORE_FALL * max(shore.y - max(shore.x, 0.0), 0.0));
    return smoothstep(0.72, 1.1, max(bend, shore.z > 0.0 ? shore.x / max(shore.z, 1.5) : 0.0));
}

// What a steep face makes of the waves that reach it. They stand up at it, for it sends a part of them back, a wall
// twice as much as stones, and their water cannot go through it. Before stones a trough is less deep than a crest is
// high: what still runs off them fills it. Inland the waves end within the reach of a high one, so that a low rock or a
// quay is washed over and the ground behind it stays dry. x: times the height of a crest, y: times their way across,
// z: times the depth of a trough.
float3 waterFaceAt(float4 shore) {
    const float reach = clamp(0.7 + 1.5 * waterTall, 0.7, 6.0);
    const float inland = lerp(1.0, 1.0 - smoothstep(0.3 * reach, reach, -shore.z), shore.w);
    const float band = clamp(2.2 * waterTall, 1.0, 7.0);
    const float near = shore.w * exp(-shore.z * shore.z / (band * band));
    const float upright = waterUpright(shore), sends = wd.surf.y * lerp(0.45, 1.0, upright) * near;
    return inland * float3(1.0 + sends, 1.0 - 0.7 * near, lerp(1.0 - 0.45 * near, 1.0 + 0.5 * sends, upright));
}

// Which of the two heights of waterFaceAt counts where the water stands `high` over the level (m).
float waterFaceGain(float3 face, float high) {
    return lerp(face.z, face.x, smoothstep(-1.0, 1.0, high / (0.25 * waterTall + 0.05)));
}

// What water that runs inland over stone has lost of its height there (m): on a flat quay this ends its way, a cliff
// hardly knows of it. Uneven, so that it ends in tongues.
float waterInlandLoss(float4 shore, float2 xz) {
    return max(-shore.z, 0.0) * (0.06 + 0.20 * valueNoise(xz * 0.47) + 0.10 * valueNoise(xz * 1.9));
}

// The side of a texel of what waterShoreAt reads at a place (m). The shores are measured on 512 texels at most
// (WaterRenderer::resolveBed).
float waterShoreTexel(float2 xz) {
    float texel = 0.0;
    for (int layer = QUENCH_WATER_BED_SHORES - 1; layer >= 0; --layer) {
        const float4 place = wd.bed[layer];
        const float2 uv = (xz - place.xy) * place.z + 0.5;
        const float2 edge = min(uv, 1.0 - uv);
        const float inside = place.z > 0.0 ? saturate(min(edge.x, edge.y) * 16.0) : 0.0;
        [branch] if (inside > 0.0) texel = lerp(texel, 1.0 / (place.z * clamp(wd.surf.w, 1.0, 512.0)), inside);
    }
    return texel;
}

// The way from the shore to the open water at a place (world xz, unit; 0 far from any shore), over at least a texel to
// both sides: between the texels of a coarse layer the slope jumps from one to the next, and from afar the foam of a
// mole's head stood in ribs.
float2 waterSeaward(Texture2DArray<float4> map, SamplerState mapSampler, float2 xz, float span) {
    span = max(span, waterShoreTexel(xz));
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
// collar, here wide and there gone, that turns within tens of seconds. A low sea makes a narrow one, no thin one. `xz` is
// the water's place.
float waterCollar(float4 shore, float tall, float2 xz, float time) {
    const float uneven = 0.62 * valueNoise(xz * 0.13 + float2(0.023 * time, 3.1)) +
                         0.38 * valueNoise(xz * 0.41 + float2(7.7, -0.041 * time));
    const float wide =
        0.20 + tall * (0.45 + 6.5 * uneven * uneven * uneven + 0.8 * uneven) * (1.0 + 0.6 * smoothstep(2.0, 5.0, tall));
    const float off = max(shore.z, 0.0) / wide;
    return shore.w * smoothstep(0.03, 0.65, tall) * exp(-off * sqrt(off)) * (0.80 + 0.30 * smoothstep(0.5, 2.0, tall));
}

// The heaps that white water stands in before stone (m, about as far up as down), where the sea stands `tall` m high:
// water that has just been thrown about boils in domes of some metres with lumps of a metre on them, and they change
// within seconds. `xz` is the water's place.
float waterBoils(float2 xz, float tall, float time) {
    const float domes = valueNoise(xz * 0.62 + float2(0.37 * time, 11.0)) + valueNoise(xz * 0.71 + float2(5.0, -0.43 * time));
    const float lumps = valueNoise(xz * 1.9 + float2(23.0, 0.9 * time)) + valueNoise(xz * 2.3 - float2(0.8 * time, 31.0));
    return min(0.10 + 0.13 * tall, 0.45) * (0.75 * (domes - 1.0) + 0.40 * (lumps - 1.0));
}

// Where the surf map holds a place of the water at rest: its uv (xy) and how much of it shows there (z).
float3 waterSurfPlace(float2 rest) {
    const float2 uv = (rest - wd.surfMap.xy) * wd.surfMap.z + 0.5;
    const float2 rim = min(uv, 1.0 - uv);
    return float3(uv, wd.surfMap.z > 0.0 ? smoothstep(0.0, 0.14, min(rim.x, rim.y)) : 0.0);
}

#endif
