// Both the colour and the sun visibility pass rasterize water_vs. Clip the same displaced points in both.
struct WaterVaryings {
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    // xy: the rest position of the water here (world xz), z: how much of the waves the rings leave (they fade out
    // toward the last ring's rim; the skirt beyond it is flat), w: the wind's gust here along the mean wind, as a
    // share of it (0: the mean wind, or no weather)
    float4 rest : TEXCOORD1;
    // x: the height of the open sea's waves here (m over the level), before a shore takes its share of them, y: how
    // far the mesh is lifted here for the wash up a shore (m; waterWashLift), z: a basin's cat's paw here (-1: the
    // smooth lane of a lull .. 1: the middle of a paw; 0: none)
    float3 open : TEXCOORD2;
};

// Whether a world xz is outside a water with an end (WaterDrawUniforms::bounds).
bool waterOutside(float2 xz) { return wd.bounds.z > 0.0 && any(abs(xz - wd.bounds.xy) > wd.bounds.zw); }

// Use the displaced point, not the rest grid. Project onto the interpolated boat frame
// so a heeled cockpit stays dry without cutting a world-aligned hole beside the boat.
bool waterInHull(float3 world) {
    const float3 p = world - wd.hullCentre.xyz;
    const float z = dot(p, wd.hullAft.xyz);
    const float y = dot(p, wd.hullUp.xyz);
    if (abs(z) >= wd.hullVee.z || abs(y) >= wd.hullUp.w) return false;
    const float x = abs(dot(p, wd.hullRight.xyz));
    [branch] if (x < wd.hullVee.w) {
        // A shelf can continue past the transom. Include its inner edge so a full deck covers the centreline.
        const float4 along = z - wd.shelfBow;
        const float4 inner = wd.shelfInner + along * wd.shelfSlope;
        const float4 margin = min(min(along, wd.shelfStern - z), min(y - wd.shelfBottom, wd.shelfOuter - x));
        if (any(min(margin, step(inner, x.xxxx)) > 0.0)) return true;
    }
    if (abs(z) >= wd.hullCentre.w) return false;
    const float up = saturate((y + wd.hullUp.w) * wd.hullVee.y);
    const float bow = lerp(wd.hullVee.x, wd.hullRight.w, up);
    const float4 widths = lerp(wd.hullKeel, wd.hullWidths, up);
    const float4 t = saturate(z * wd.hullAft.w + float4(2.0, 1.0, 0.0, -1.0));
    const float width = bow + dot(t, widths - float4(bow, widths.xyz));
    return x < width;
}
