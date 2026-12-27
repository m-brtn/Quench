#ifndef QUENCH_SKY_HLSLI
#define QUENCH_SKY_HLSLI

// Sky radiance for a view direction: a gradient between the horizon and the zenith colors with a glow around the
// sun, mixed with single scattering in a flat exponential atmosphere. From TrailForge (skyRadiance, paletteSky,
// atmosphere, hazeColor), with its time-of-day palette replaced by the scene's Environment (FrameUniforms).

#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"

// Single scattering in a flat exponential atmosphere (Hoffman and Preetham 2002): Rayleigh (per wavelength, scale
// height 8 km) and Mie (1.2 km) with Kasten-Young air mass along the view and toward the sun, so the sky turns blue
// overhead, pale at the horizon and red where sunlight crosses more air. Unit sun irradiance.
float quenchAirMass(float y) {
    const float zenithDeg = acos(clamp(y, 0.0, 1.0)) * 57.29578;
    return 1.0 / (max(y, 0.0) + 0.50572 * pow(max(96.07995 - zenithDeg, 1e-3), -1.6364));
}

float3 quenchAtmosphere(float3 dir, float3 sun) {
    const float3 bR = float3(5.8e-3, 13.5e-3, 33.1e-3); // 1/km
    const float3 ozone = float3(0.0098, 0.028, 0.0013); // vertical optical depth of the ozone layer
    const float bM = 3.0e-3, HR = 8.0, HM = 1.2;
    const float mv = quenchAirMass(dir.y), ms = quenchAirMass(sun.y);
    const float3 tauV = bR * HR * mv + bM * 1.1 * HM * mv;
    // Most scattering happens well above the ground, where sunlight has crossed only part of the air column (0.35 of
    // the ground-level air mass); ozone removes the green that the plain model leaves at low sun. By day the light near
    // the horizon is scattered far below that layer: taken through all of it the horizon was a lilac band, bare to
    // see from high over the haze.
    const float across = lerp(mv, min(mv, 3.0), smoothstep(0.05, 0.3, sun.y));
    const float3 sunT = exp(-((bR * HR + bM * 1.1 * HM) * 0.35 + ozone) * ms - ozone * 0.5 * across);
    const float mu = dot(dir, sun);
    const float pR = 0.0596831 * (1.0 + mu * mu);
    const float g = 0.76;
    const float inverse = rsqrt(max(1.0 + g * g - 2.0 * g * mu, 1e-4));
    const float pM = 0.0795775 * (1.0 - g * g) * inverse * inverse * inverse;
    return sunT * (bR * pR + bM * pM) / (bR + bM) * (1.0 - exp(-tauV));
}

float3 quenchTwilightColor() {
    return float3(quenchFrame.skyHorizon.w, quenchFrame.skyAmbient.w, quenchFrame.groundAmbient.w);
}

// The light that stays in the air around a sun near the horizon or below it (render::Environment::twilight). Along the
// horizon toward the sun the light has come the longest way and only its red and gold are left; higher up the way is
// shorter, and the colours go over gold and a pale straw into the blue of the gradient. On the far side the last of the
// light is a rose band over the earth's shadow, which climbs as the sun sinks. rgb: the light, a: how much of the
// gradient's blue the long way takes out there.
float4 quenchTwilight(float3 dir) {
    const float2 sun = quenchFrame.sunDir.xz / max(length(quenchFrame.sunDir.xz), 1e-4);
    const float up = max(dir.y, 0.0);
    const float toward = dot(dir.xz, sun); // the cosine of the bearing from the sun along the horizon, 0 overhead
    const float x = saturate(0.5 + 0.5 * toward);
    const float near = x * x * sqrt(x);
    const float below = saturate(-quenchFrame.sunDir.y);
    const float low = up * (1.0 + 11.0 * below); // the arch sinks after the sun
    const float3 arch = float3(0.50, 0.115, 0.008) * exp(-17.0 * low) + float3(0.42, 0.200, 0.052) * exp(-6.2 * low) +
                        float3(0.10, 0.112, 0.082) * exp(-2.7 * low);
    const float shadow = 0.075 + 1.3 * below;
    const float over = (up - shadow) / (up > shadow ? 0.16 : 0.07);
    const float3 rose = float3(0.105, 0.040, 0.046) * exp(-over * over) * saturate(0.35 - 0.65 * toward);
    const float strong = saturate(3.0 * quenchFrame.skyHorizon.w);
    return float4(quenchTwilightColor() * (arch * near + rose), strong * near * exp(-7.0 * up));
}

static const float3 QUENCH_TWILIGHT_LOW = float3(1.02, 0.427, 0.142); // quenchTwilight's arch along the horizon
static const float3 QUENCH_TWILIGHT_TAKES = float3(0.60, 0.38, 0.17); // what is left there of the gradient's own light

// The air around the horizon on the bearing of a direction (FrameUniforms::hazeRing, worked out once a frame in
// SkyAir.cpp): rgb the sky's radiance just above the horizon, w how much of the twilight's arch lies there.
float4 quenchHazeRing(float3 dir) {
    const float2 sun = quenchFrame.sunDir.xz;
    // Straight up and down there is no bearing: there all of them meet, and each would stand as a wedge of its own.
    const float toward = dot(dir.xz, sun) * rsqrt(max(max(dot(dir.xz, dir.xz), 0.12) * dot(sun, sun), 1e-6));
    const float at = sqrt(saturate(0.5 - 0.5 * toward)) * float(QUENCH_HAZE_RING - 1);
    const int i = min(int(at), QUENCH_HAZE_RING - 2);
    return lerp(quenchFrame.hazeRing[i], quenchFrame.hazeRing[i + 1], at - float(i));
}

// The light of the air near the ground (a haze, a fog) where `near` of the twilight's arch lies: quenchTwilight along
// the horizon. Nothing changes without a twilight.
float3 quenchAirInTwilight(float3 light, float near) {
    return light * lerp(float3(1.0, 1.0, 1.0), QUENCH_TWILIGHT_TAKES, near * saturate(3.0 * quenchFrame.skyHorizon.w)) +
           quenchTwilightColor() * QUENCH_TWILIGHT_LOW * near;
}

// The gradient sky: toward the sun the warm horizon band reaches higher, away from it the sky stays cooler.
float3 quenchGradientSky(float3 dir) {
    const float3 sun = quenchFrame.sunDir.xyz;
    const float hasSun = quenchFrame.sunDir.w;
    const float up = saturate(dir.y);
    const float mu = dot(dir, sun);
    const float toward = saturate(mu * 0.5 + 0.5) * hasSun;
    const float band = lerp(0.55, 0.28, toward * toward);
    float3 col = lerp(quenchFrame.skyHorizon.rgb, quenchFrame.skyZenith.rgb, pow(up, band));
    const float g = 0.76;
    const float inverse = rsqrt(max(1.0 + g * g - 2.0 * g * mu, 1e-4));
    const float hg = (1.0 - g * g) / (4.0 * QUENCH_PI) * inverse * inverse * inverse;
    const float ahead = saturate(mu) * saturate(mu);
    [branch] if (quenchFrame.skyHorizon.w > 0.0) {
        const float4 light = quenchTwilight(dir);
        col = col * lerp(float3(1.0, 1.0, 1.0), QUENCH_TWILIGHT_TAKES, light.a) + light.rgb;
    }
    col += quenchFrame.sunGlow.rgb * hasSun * (hg * 0.10 + 0.05 * ahead * ahead * ahead * (1.0 - up));
    return col;
}

// The moist air over a sea (render::Environment::hazeDensity): fine droplets in a layer that thins upward. They take
// much more of the green and blue light than of the red, so a short way through them is a turquoise veil. A long one,
// toward the horizon, sends all colours back and glows nearly white, the brightest place of the sky, more so toward the
// sun (quenchHazeLight); above and below it melts through turquoise into the blue.
// Under a low sun, whose light has lost its blue on the way, it takes all colours alike.
float3 quenchHazeSpectrum() { return lerp(float3(0.94, 0.95, 0.97), float3(0.52, 0.95, 1.10), quenchFrame.seaHaze.w); }

// The droplets send most of the light on forward: a short way through them takes little out of the view and adds little
// to it. A long one adds up.
float quenchHazeDeep(float depth) { return depth * depth / (depth + 0.22); }

float3 quenchHazeLight(float3 dir, float near) {
    const float g = 0.55;
    const float mu = dot(dir, quenchFrame.sunDir.xyz);
    const float inverse = rsqrt(max(1.0 + g * g - 2.0 * g * mu, 1e-3));
    const float forward = (1.0 - g * g) * inverse * inverse * inverse;
    // Along the ground the droplets light each other; upward there are fewer and fewer to do so.
    const float among = exp(-3.5 * max(dir.y, 0.0));
    const float3 light = quenchFrame.seaHazeColor.rgb * lerp(1.0, forward, quenchFrame.seaHaze.z * quenchFrame.sunDir.w);
    return quenchAirInTwilight(light, near) * among;
}
float3 quenchHazeLight(float3 dir) { return quenchHazeLight(dir, quenchHazeRing(dir).w); }

// The optical depth of all of the layer along a direction at or above the horizon. A way along the ground leaves the
// layer where the earth curves away from it, after about 90 km.
float quenchHazeDepth(float3 dir) {
    const float above = max(quenchFrame.cameraPos.y - quenchFrame.fogParams.z, 0.0);
    return quenchHazeDeep(quenchFrame.seaHaze.x * exp(-above * quenchFrame.seaHaze.y) /
                          (quenchFrame.seaHaze.y * (max(dir.y, 0.0) + 0.0105)));
}

// The sky along a direction as if there were no ground: the light of all of the air that way. The formulas above lie on a
// flat earth and end at the level of the eye. From an aircraft the horizon lies lower, a sinking of sqrt(2 h / radius), and
// ended at the eye's level the sky would have a straight line across it there. So its last degrees are bent to go on down
// to the horizon, by as much as that has sunk: at sea nothing changes.
float3 quenchSkyAir(float3 dir) {
    const float3 sun = quenchFrame.sunDir.xyz;
    const float sunk = sqrt(max(quenchFrame.cameraPos.y, 0.0) * (2.0 / 6.36e6));
    const float3 d = float3(dir.x, 0.5 * (dir.y + sqrt(dir.y * dir.y + sunk * sunk)), dir.z);
    const float3 gradient = quenchGradientSky(d);
    float3 col = gradient;
    const float atmosphere = quenchFrame.skyGround.w * quenchFrame.sunDir.w;
    if (atmosphere > 0.0) {
        // The scattering model scaled to the gradient's brightness at the zenith (the renderer has worked the scale
        // out: every surface reads this sky in its haze); the gradient carries twilight.
        const float day = smoothstep(-0.06, 0.05, sun.y);
        col = lerp(gradient, quenchAtmosphere(d, sun) * (quenchFrame.seaHazeColor.w * 0.85) + gradient * 0.25,
                   day * atmosphere);
    }
    if (quenchFrame.seaHaze.x > 0.0) {
        const float3 through = exp(-quenchHazeDepth(d) * quenchHazeSpectrum());
        col = col * through + quenchHazeLight(d) * (1.0 - through);
    }
    return col;
}

// Sky radiance without the sun disc: the sky pass and the environment light of surfaces.
float3 skyRadiance(float3 dir) {
    const float3 col = quenchSkyAir(dir);
    // Below the horizon: the ground color, through haze near the horizon.
    const float3 below = lerp(quenchFrame.fogColor.rgb * 0.85, quenchFrame.skyGround.rgb, saturate(-dir.y * 4.0));
    return dir.y < 0.0 ? lerp(col, below, saturate(-dir.y * 12.0)) : col;
}

// Haze color along a view ray: the fog color, warmed toward the sun; with the scattering sky also the sky color just
// above the horizon in that direction (aerial perspective: distant land fades into the sky behind it). Under the
// scene's clouds (FrameUniforms::overcast, 0 without them) the sun does not reach the haze and the sky behind the
// land is the clouds' grey: else the horizon toward a low sun glows under a closed deck, and the water mirrors it.
float3 hazeColor(float3 rd, float4 ring) {
    const float hasSun = quenchFrame.sunDir.w;
    const float cover = quenchFrame.overcast.w;
    float ahead = saturate(dot(rd, quenchFrame.sunDir.xyz));
    ahead *= ahead;
    ahead *= ahead;
    const float sunAmt = ahead * ahead * hasSun * (1.0 - cover);
    const float3 base = quenchAirInTwilight(
        quenchFrame.fogColor.rgb + quenchFrame.sunGlow.rgb * 0.22 * sunAmt * quenchFrame.fogParams.w,
        ring.w * 0.7 * (1.0 - cover));
    const float atmosphere = quenchFrame.skyGround.w * hasSun;
    if (atmosphere <= 0.0) return base;
    const float3 sky = ring.rgb;
    return lerp(base, sky * (luminance(base) / max(luminance(sky), 1e-5)) * 0.5 + sky * 0.5, 0.6 * atmosphere);
}
float3 hazeColor(float3 rd) { return hazeColor(rd, quenchHazeRing(rd)); }

// The disc's radiance is at least this many times the sky radiance at the sun's centre: with a low sun the scattering
// sky's Mie peak is brighter than the palette's disc, which would otherwise show as a darker spot in the glow.
static const float QUENCH_SUN_OVER_SKY = 4.0;

// The sun disc added to the sky radiance (the sky is light scattered in front of the sun): a slightly brighter core, a
// soft edge, faded out with the palette's disc radiance.
float3 quenchSunDisc(float3 col, float3 dir) {
    if (quenchFrame.sunDir.w <= 0.0) return col;
    const float3 sun = quenchFrame.sunDir.xyz;
    const float mu = dot(dir, sun);
    const float cosR = quenchFrame.sunDisc.w;
    const float edge = (1.0 - cosR) * 0.04;
    const float disc = smoothstep(cosR - edge, cosR + edge, mu);
    const float3 base = quenchFrame.sunDisc.rgb;
    const float l = luminance(base);
    if (disc <= 0.0 || l <= 0.0) return col;
    const float3 radiance = base * max(1.0, QUENCH_SUN_OVER_SKY * luminance(skyRadiance(sun)) / l);
    const float core = saturate((mu - cosR) / max(1.0 - cosR, 1e-6));
    return col + radiance * (0.85 + 0.35 * sqrt(core)) * disc * saturate(l * 4.0);
}

#endif
