#ifndef QUENCH_WATER_WIND_HLSLI
#define QUENCH_WATER_WIND_HLSLI

#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"

// The wind over the open sea, patch by patch: -1 in a lull, where the water lies smooth and shows the sky, to 1 where
// the wind presses and its ripples darken the water (WaterLook::windPatches). Seen from afar this is what is left of
// the sea's texture: the waves are smaller than a pixel there. Four sizes, drawn out along the wind: fields some
// patches wide, the patches, and two of streaks that fray them. Each fades out as a pixel outgrows it, and the
// two halves of each drift at different speeds, so that the patches change shape on their way.
float waterWindPatch(float2 rest, float longSide, float2 dir, float inverseSize) {
    const float2 p = float2(dot(rest, dir) * 0.5, rest.y * dir.x - rest.x * dir.y) * inverseSize;
    const float drift = quenchFrame.cameraPos.w * inverseSize * 0.5;
    const float wide = longSide * inverseSize;
    const float2 bend = 0.9 * float2(valueNoise(p * 0.9 + 71.3), valueNoise(p * 0.7 + 5.3));
    float sum = 0.0;
    const float4 often = float4(0.31, 1.0, 3.3, 10.3), much = float4(0.55, 0.50, 0.30, 0.18);
    [unroll] for (int k = 0; k < 4; ++k) {
        const float2 q = (p + bend) * often[k];
        const float d = drift * often[k];
        const float n = valueNoise(q - float2(2.2 * d, 0.0) + 17.0 * k) +
                        valueNoise(q * 1.31 - float2(3.9 * d, 0.0) + 41.0 + 17.0 * k) - 1.0;
        sum += n * much[k] * (1.0 - smoothstep(0.35, 1.2, wide * often[k]));
    }
    // More lull than gust: a pixel full of rough water only shows a blurred sky, a grey haze without waves.
    return clamp(2.1 * sum - 0.3, -1.0, 0.8);
}

// A gust steepens the short waves. Swell keeps its shape. Waves smaller than a pixel
// change the variance of the slopes instead, with more room to smooth a lull.
float waterWindSlope(float squall, float texels) { return 1.0 + 0.64 * squall * smoothstep(2.0, 9.0, texels); }
float waterWindRuffle(float blown) { return exp2(blown * (blown > 0.0 ? 0.6 : 1.7)); }

// Fraction of the slope spread in the reflected image. Full spread loses a low bank a few hundred metres away.
static const float kWaterImageSpread = 0.62;

// A reflection follows the slopes of the longer waves. A cascade holds about 13.2 of
// its middle wavelengths across its patch, so the shorter bands fade first.
float waterImageSpan(float shortSide, float longSide) {
    return 0.05 + 3.0 * shortSide + 0.35 * min(longSide, 40.0 * shortSide);
}
float waterImageKeep(float scale, float imageSpan) {
    const float span = 13.2 * scale * imageSpan;
    return 1.0 / (1.0 + span * span);
}

#endif
