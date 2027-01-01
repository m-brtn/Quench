#ifndef QUENCH_WATER_SHELTER_HLSLI
#define QUENCH_WATER_SHELTER_HLSLI

// What headlands, islands and walls leave of the sea's waves (docs/water.md, "Shelter"; water::ShelterField::at): the
// includer names its WaterShelterUniforms WATER_SHELTER and asks only where WATER_SHELTER.state.x > 0.

float4 waterShelterOf(Texture2DArray<float4> map, SamplerState mapSampler, float2 xz, int first, int squares) {
    float4 share = float4(1.0, 1.0, 1.0, 1.0);
    for (int i = 0; i < squares; ++i) {
        const float4 place = WATER_SHELTER.places[first + i];
        const float2 uv = (xz - place.xy) * place.z + 0.5;
        const float inside = quenchWaterShelterWeight(uv);
        [branch] if (inside > 0.0) {
            share = lerp(share, map.SampleLevel(mapSampler, float3(uv, float(first + i)), 0.0) * QUENCH_WATER_SHELTER_TOP,
                         inside);
        }
    }
    return share;
}

// The share of each cascade's waves at a world xz.
float4 waterShelterAt(Texture2DArray<float4> map, SamplerState mapSampler, float2 xz) {
    float4 share =
        waterShelterOf(map, mapSampler, xz, int(WATER_SHELTER.layers.x), int(WATER_SHELTER.state.x));
    [branch] if (WATER_SHELTER.state.z < 1.0) {
        const float4 before =
            waterShelterOf(map, mapSampler, xz, int(WATER_SHELTER.layers.y), int(WATER_SHELTER.state.y));
        share = lerp(before, share, WATER_SHELTER.state.z);
    }
    return share;
}

// What such shares leave of the whole sea's height.
float waterShelterHeight(float4 share) { return sqrt(dot(share * share, WATER_SHELTER.bands)); }

// ShelterField::paint: from deep blue (no waves) over green and yellow to red (the open sea), white over that.
float3 waterShelterPaint(float4 share) {
    const int what = int(WATER_SHELTER.state.w);
    if (what > 4) return 0.6 * share.rgb;
    const float s = what == 1 ? share.x : what == 2 ? share.y : what == 3 ? share.z : share.w;
    const float3 low = lerp(float3(0.01, 0.02, 0.16), float3(0.02, 0.35, 0.30), saturate(s / 0.35));
    const float3 high = lerp(float3(0.60, 0.50, 0.04), float3(0.55, 0.05, 0.03), saturate((s - 0.7) / 0.3));
    return lerp(lerp(low, high, smoothstep(0.35, 0.7, s)), float3(0.8, 0.8, 0.8), saturate((s - 1.0) / 0.4));
}

#endif
