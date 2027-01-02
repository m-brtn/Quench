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

// Behind a wall the long waves die out. The remaining chop gives away the square of the
// shortest cascade every few metres. Read its slopes as in a basin, with the same shifts
// for a reflected ray and for the eye. Keep the simulation, displacement and breakers intact.
float2 waterLeeSlope(Texture2DArray<float4> slopes, SamplerState samplerOf, float2 slope, float2 rest,
                     float scale, float3 uv, float2 dx, float2 dy, float height) {
    const float mixIn = (1.0 - smoothstep(0.06, 0.35, height)) * smoothstep(1.0 / 16.0, 1.0 / 9.0, scale);
    [branch] if (mixIn > 0.0) {
        const QuenchWaterTaps t = quenchWaterTaps(rest, 1.0 / scale, int(uv.z));
        float2 chop = float2(0.0, 0.0);
        [branch] if (t.weights.x > 0.0)
            chop += slopes.SampleGrad(samplerOf, uv + float3(t.shifts.xy, 0.0), dx, dy).xy * t.weights.x;
        [branch] if (t.weights.y > 0.0)
            chop += slopes.SampleGrad(samplerOf, uv + float3(t.shifts.zw, 0.0), dx, dy).xy * t.weights.y;
        [branch] if (t.weights.z > 0.0)
            chop += slopes.SampleGrad(samplerOf, uv + float3(t.shift.xy, 0.0), dx, dy).xy * t.weights.z;
        // Preserve the slope variance through the mouth of the harbour.
        const float2 weights = normalize(float2(1.0 - mixIn, mixIn));
        slope = weights.x * slope + weights.y * chop;
    }
    return slope;
}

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
