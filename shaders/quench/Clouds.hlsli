#ifndef QUENCH_CLOUDS_HLSLI
#define QUENCH_CLOUDS_HLSLI

// What surfaces and a game's passes see of the scene's clouds (docs/weather.md, "Light under the clouds"): the clouds'
// shadow on the sun's light and the sky under them. Without a weather or with clouds off both are the plain ones
// (FrameUniforms::cloudShadow.w and ::overcast.w are 0).

#include "quench/Frame.hlsli"
#include "quench/Sky.hlsli"

// The share of the sun's light the clouds let through to a world point (1 without cloud shadows). The cloud shadow
// map (the first region of the weather maps, surface sampler 14) holds the transmittance along the sun's direction of
// the clouds above a plane (render::RenderSettings::cloudShadowHeight); a point reads it where its line toward the
// sun meets that plane (here: y = 0, the map's corner in FrameUniforms::cloudShadow moved to match). Over the outer
// twentieth of the map's width it fades to `outside`: past the map there are only its edge texels drawn out, which
// show as stripes along its axes in the distance (the shafts of rain and snow reach farther than the map). The map
// also says at what height the clouds on that line are (g their mean height, b its deviation, km, each times
// 1 - r): a point takes the share of them above it, none before mean - 1.73 deviations, all past mean + 1.73 (the
// ends of an even spread), so a mountain is in the clouds' shadow below them and in the sun above them.
// A texel is some 47 m wide and in a cloud's shadow or beside it: read as it is, the shadow's outline would be a
// staircase. `smoothed` rounds it (a cubic B-spline in four readings).
float3 quenchCloudShadowMap3(Texture2D<float4> maps, SamplerState s, float2 uv, bool smoothed) {
    // Clamped to the region's edge texels, as a texture of its own would be.
    const float size = float(QUENCH_RAIN_MAP_ROW);
    const float edge = 0.5 / size;
    const float rows = size / float(QUENCH_WEATHER_MAPS_HEIGHT);
    if (!smoothed) return maps.SampleLevel(s, float2(uv.x, clamp(uv.y, edge, 1.0 - edge) * rows), 0.0).rgb;
    const float2 p = uv * size - 0.5;
    const float2 f = frac(p);
    const float2 g = 1.0 - f;
    const float2 w0 = g * g * g / 6.0;
    const float2 w3 = f * f * f / 6.0;
    const float2 w1 = 2.0 / 3.0 - 0.5 * f * f * (2.0 - f);
    const float2 low = w0 + w1;
    const float2 a = (floor(p) - 0.5 + w1 / low) / size;
    const float2 b = (floor(p) + 1.5 + w3 / (1.0 - low)) / size;
    const float2 v = clamp(float2(a.y, b.y), edge, 1.0 - edge) * rows;
    return lerp(lerp(maps.SampleLevel(s, float2(b.x, v.y), 0.0).rgb, maps.SampleLevel(s, float2(a.x, v.y), 0.0).rgb, low.x),
                lerp(maps.SampleLevel(s, float2(b.x, v.x), 0.0).rgb, maps.SampleLevel(s, float2(a.x, v.x), 0.0).rgb, low.x), low.y);
}

float quenchCloudShadow(Texture2D<float4> maps, SamplerState s, float3 P, float outside, bool smoothed) {
    if (quenchFrame.cloudShadow.w <= 0.0) return 1.0;
    const float3 sun = quenchFrame.sunDir.xyz;
    const float2 ground = P.xz - sun.xz * (P.y / max(sun.y, 0.05));
    const float2 uv = (ground - quenchFrame.cloudShadow.xy) * quenchFrame.cloudShadow.z;
    const float2 off = abs(uv - 0.5) * 2.0;
    const float beyond = smoothstep(0.9, 1.0, max(off.x, off.y));
    [branch] if (beyond >= 1.0) return outside;
    const float3 m = quenchCloudShadowMap3(maps, s, uv, smoothed);
    float through = m.r;
    const float taken = 1.0 - m.r;
    [branch] if (taken > 0.004) {
        const float mean = m.g / taken;
        const float spread = max(m.b / taken, 0.02) * 1.73;
        const float below = saturate((P.y * 0.001 - (mean - spread)) / (2.0 * spread));
        if (below > 0.0) through = below >= 1.0 ? 1.0 : pow(max(through, 1e-5), 1.0 - below);
    }
    return lerp(through, outside, beyond);
}

// In one reading, for the many steps of a ray through the air.
float quenchCloudShadow(Texture2D<float4> maps, SamplerState s, float3 P, float outside) {
    return quenchCloudShadow(maps, s, P, outside, false);
}

// What rain leaves of the sun on its way to a surface. A low sun shines in under a shower's cloud, and yet has kilometres
// of rain to come through. Over a sea (quenchFrame.seaHaze), by the rain at the camera, so for the surfaces around it.
float quenchRainOnSun(float3 P) {
    const float falls = quenchFrame.rain.z * (1.0 - quenchFrame.snow.y);
    if (quenchFrame.seaHaze.x <= 0.0 || falls <= 0.0) return 1.0;
    const float below = quenchFrame.rainGrid.w > 0.0 ? max(quenchFrame.rainGrid.w - P.y, 0.0) : 1000.0;
    const float way = min(below / max(quenchFrame.sunDir.y, 0.05), 3000.0);
    const float near = 1.0 - smoothstep(1000.0, 3000.0, length(P.xz - quenchFrame.cameraPos.xz));
    return exp(-0.0012 * falls * way * near);
}

// On a surface, fading to the share of the sun's light that the cover around the camera lets through.
float quenchCloudShadow(Texture2D<float4> maps, SamplerState s, float3 P) {
    return quenchCloudShadow(maps, s, P, 1.0 - quenchFrame.overcast.w, true) * quenchRainOnSun(P);
}

// The clouds in front of what is drawn after them. The volumetric clouds say of every view ray where on it they are
// (render's cloud_march_fs, accumulated over the frames; the 2D layer says the same of itself): r their mean distance
// and g the deviation about it (km), both times b, the share of the light behind them that they take.
//
// quenchCloudsFront: how much of a ray's clouds lies in front of a point at `distance` (m) on it: none before mean -
// 1.73 deviations (or before the eye, for a camera in a cloud), all past mean + 1.73 (the ends of an even spread with
// that mean and deviation), in proportion between. Right where the ray's clouds lie together, in front of the point or
// behind it; where a thin cloud before the point and a thick one far behind it share a ray, the near one counts for less
// than it is.
float quenchCloudsFront(float3 clouds, float distance) {
    if (clouds.b <= 0.002) return 0.0;
    const float mean = clouds.r / clouds.b;
    const float spread = max(clouds.g / clouds.b, 0.005) * 1.73;
    const float from = max(mean - spread, 0.0);
    return saturate((distance * 0.001 - from) / (mean + spread - from));
}

// The share of a point's light that the clouds in front of it take. For what is blended over an image that already has
// its clouds: its own share of the pixel goes down by this, and the pixel keeps the image's clouds.
float quenchCloudsTaken(float3 clouds, float distance) { return clouds.b * quenchCloudsFront(clouds, distance); }

// What a flash of lightning adds to clouds that hide all behind them, along a ray: it lights them from within, around
// it the most.
float3 quenchCloudFlash(float3 dir) {
    const float around = exp((dot(dir, quenchFrame.lightning.xyz) - 1.0) * 6.0);
    return quenchFrame.lightningColor.rgb * (quenchFrame.lightning.w * (around + 0.1));
}

// The sky with the scene's clouds as one overcast amount: the plain sky blended toward the radiance of the cloud
// bases by how overcast it is around the camera. What rays that miss the scene see (ray-traced reflections, the
// probe grid, the path tracer); surfaces read the sky cube with the clouds themselves where there is one.
float3 quenchCloudySky(float3 dir) {
    const float3 sky = skyRadiance(dir);
    if (quenchFrame.overcast.w <= 0.0) return sky;
    return lerp(sky, quenchFrame.overcast.rgb, quenchFrame.overcast.w * saturate(dir.y * 4.0 + 0.6));
}

// The share of the sun's light the traced effects' hits get under the clouds: what an even cover lets through on
// average (the hits do not read the cloud shadow map, which covers the ground near the camera only).
float quenchOvercastSun() { return 1.0 - quenchFrame.overcast.w; }

// The same for a hit at P, with what the rain on the way takes, as on the surfaces that the camera sees.
float quenchOvercastSun(float3 P) {
    return quenchOvercastSun() * (quenchFrame.cloudShadow.w > 0.0 ? quenchRainOnSun(P) : 1.0);
}

// The sky a surface reflects along R, without the sun's disc (surface sampler 15): the cube of the sky with its
// clouds, blurred by its mips as wide as the roughness spreads the image, or the clear sky's. A device that can draw neither has the sky's
// gradient under the cover: the formulas of the whole sky here would cost every pixel time, also where the cube is read.
float3 quenchSkyReflection(TextureCube<float4> cube, SamplerState s, float3 R, float roughness) {
    [branch] if (quenchFrame.skyCube.x > 0.0) {
        // The lobe's width goes with the square of the roughness, a level's texels are twice as wide as the last one's.
        const float level = quenchFrame.skyCube.y + 2.0 * log2(max(roughness, 0.01)) - 0.65;
        return cube.SampleLevel(s, R, clamp(level, 0.0, quenchFrame.skyCube.y)).rgb;
    }
    const float3 above = lerp(quenchFrame.skyHorizon.rgb, quenchFrame.skyZenith.rgb, sqrt(saturate(R.y)));
    return lerp(lerp(above, quenchFrame.skyGround.rgb, saturate(-12.0 * R.y)), quenchFrame.overcast.rgb,
                quenchFrame.overcast.w);
}

#endif
