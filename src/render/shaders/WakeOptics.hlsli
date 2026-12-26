#ifndef QUENCH_WAKE_OPTICS_HLSLI
#define QUENCH_WAKE_OPTICS_HLSLI

// Foam gathers a little at a breaking crest and thins in the trough beside it. Foam floats up and down with the
// waves: more than a hint of this draws the troughs as dark ditches through the white water.
float2 wakeConcentration(float elevation, float shown) {
    const float crest = smoothstep(0.04, 0.21, elevation);
    const float trough = smoothstep(0.03, 0.16, -elevation);
    return 1.0 + shown * float2(0.35 * crest - 0.16 * trough, -0.10 * trough);
}

// Feather the same thin edge in the surface draw and the map for reflected views.
float wakeCloud(float density) { return saturate(density) * smoothstep(0.0, 0.16, density); }

// Light returned by entrained air inside the water. Use the same estimate in the surface draw and
// in reflected views. The sky and sun reflected at the interface still show over the bubbles.
float3 wakeScatter(float3 under, float3 extinction, float3 white, float air, float viewY) {
    // At a grazing angle the refracted view crosses more of the cloud.
    // Approximate the fraction of it returning direct light by the inverse path length.
    const float cosine = sqrt(1.0 - 0.75 * 0.75 * (1.0 - viewY * viewY));
    const float3 milk = 0.92 * exp(-extinction * lerp(2.8, 1.5, air) / cosine) * white;
    // At low concentrations the light returned is roughly proportional to
    // the bubble count. At higher densities the bubbles shade one another.
    return lerp(under, milk, cosine * air * (0.46 - 0.08 * air));
}

#endif
