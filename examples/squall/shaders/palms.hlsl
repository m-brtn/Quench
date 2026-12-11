// Instance custom.xy and .zw are the world wind at the crown, filtered for the heavy stem and light fronds.
// Both filters run once per tree. Geometry carries distance along the rachis and along the individual leaflet.
#include "quench/Surface.hlsli"

#if defined(QUENCH_STAGE_VERTEX)
float3 pitchDownwind(float3 p, float2 wind, float angle) {
    float sn, cs;
    sincos(angle, sn, cs);
    const float along = dot(p.xz, wind);
    p.xz += wind * (p.y * sn + along * (cs - 1.0));
    p.y = p.y * cs - along * sn;
    return p;
}

float3 yaw(float3 p, float angle) {
    float sn, cs;
    sincos(angle, sn, cs);
    return float3(cs * p.x - sn * p.z, p.y, sn * p.x + cs * p.z);
}

void windInLeaves(inout QuenchVertexIn v, InstanceData inst) {
    // The stipe has its own repeating scanned bark UVs; the separate strip at 512 identifies those
    // vertices before the texture is sampled. Its bend follows height in metres, independent of the UVs.
    const bool stipe = v.uv.x >= 512.0;
    const bool pinna = v.color.a >= 4.0;
    const float attachment = pinna ? v.color.a - 4.0 : v.uv.x;
    const float bladeLength = pinna ? v.uv.x : v.uv.y;
    if (pinna) {
        v.uv.x += 300.0;
        // Sky visibility through the surrounding fronds. A distal pinna looks into clear sky, while the
        // same tissue under the crown receives much less diffuse transmission, even with no direct sun.
        const float radial2 = dot(v.position.xz, v.position.xz) / (4.1 * 4.1);
        const float top = 9.0 + 1.9 * sqrt(saturate(1.0 - radial2));
        const float overhead = max(0.0, top - v.position.y) * saturate(1.3 - radial2);
        v.color.a = exp(-0.47 * overhead);
    }
    const bool scannedLeaf = v.uv.x < -4.0;
    const float leafWeight = v.color.a;
    if (scannedLeaf) v.color.a = 1.0;
    const float2 crownWind = inst.custom.zw;
    const float speed = length(crownWind);
    if (speed < 0.001) return;
    // Plants are uniformly scaled. Directions in their local frame need only the instance rotation.
    const float3x3 toLocal = transpose((float3x3)inst.model);
    float2 leafDir = mul(toLocal, float3(crownWind.x, 0, crownWind.y)).xz;
    leafDir /= max(0.001, length(leafDir));
    const float t = quenchFrame.windTime.x;
    const float3 root = mul(inst.model, float4(0, 0, 0, 1)).xyz;
    const float seed = dot(root.xz, float2(0.37, 0.28));

    // The underplanting flexes from the soil. A leaflet's midrib follows its petiole.
    if (v.uv.x < -1.5) {
        const float weight = scannedLeaf ? leafWeight : saturate(v.uv.y);
        const float theta = min(0.31, speed * 0.012) * weight;
        v.position = pitchDownwind(v.position, leafDir, theta);
        v.normal = pitchDownwind(v.normal, leafDir, theta);
        v.tangent.xyz = pitchDownwind(v.tangent.xyz, leafDir, theta);
        const float shiver = (0.020 * min(speed / 9.0, 1.7)) * weight * weight;
        v.position.y += shiver * sin(6.2831853 * frac(t * 1.75) + seed + dot(v.position.xz,float2(2.5,3.1)));
        return;
    }

    const float trunkSpeed = length(inst.custom.xy);
    float2 trunkDir = mul(toLocal, float3(inst.custom.x, 0, inst.custom.y)).xz;
    trunkDir /= max(0.001, length(trunkDir));
    const bool isFrond = !stipe && v.uv.x >= 0.0;
    const float trunkWeight = stipe ? saturate(v.position.y/9.0) : (isFrond ? 1.0 : saturate(v.uv.y));
    const float trunkRoll = (0.010 * min(24.0, trunkSpeed)) * trunkWeight;

    if (isFrond) {
        // Frond numbers carry the individual phase. The tangent of its stem in plan is stored in the UV's
        // integer part as an azimuth bin, so all leaflets turn around the same axis as the stem they grow on.
        const float key = floor(attachment);
        const float along = frac(attachment);
        const float leaflet = max(0.0, bladeLength);
        const float phi = key * (6.2831853 / 256.0);
        const float2 radial = float2(cos(phi), sin(phi));
        const float strain = min(speed / 15.0, 1.65);
        const float phase = seed + phi * 2.4 - along * 1.5;
        const float slow = sin(6.2831853 * frac(t * 0.50) + phase)
                         + 0.38 * sin(6.2831853 * frac(t * 0.875) - 1.7 * phase);
        // An upwind frond lifts and folds back. Crosswind fronds stream sideways, while sheltered
        // petioles carry the load with a delay. Size and stiffness are stable for each tree.
        const float windward = saturate(-dot(radial, leafDir));
        const float compliance = 0.81 + 0.39 * frac(sin(seed * 1.79 + 1.4) * 352.8);
        const float load = strain * compliance * along * (.39 + .61 * along);
        const float crosswind = radial.x * leafDir.y - radial.y * leafDir.x;
        const float twist = crosswind * load * (.97 + .19 * slow);
        const float bend = load * (.30 + .41 * windward + .21 * slow);
        const float3 hub = float3(0, 9, 0);
        float3 blade = yaw(v.position - hub, twist);
        blade = pitchDownwind(blade, leafDir, bend);
        const float flick = sin(6.2831853 * frac(t * 2.25) + phase * 2.9 - 5.0 * along)
                          + 0.5 * sin(6.2831853 * frac(t * 3.5) - phase - 11.0 * along);
        const float tip = leaflet * leaflet * strain;
        blade.y += 0.105 * tip * flick;
        blade.xz += leafDir * (0.20 + 0.047 * flick) * tip;
        v.position = hub + blade;
        v.normal = pitchDownwind(yaw(v.normal, twist), leafDir, bend + 0.16 * tip * flick);
        v.tangent.xyz = pitchDownwind(yaw(v.tangent.xyz, twist), leafDir, bend + 0.16 * tip * flick);
    }
    v.position = pitchDownwind(v.position, trunkDir, trunkRoll);
    v.normal = pitchDownwind(v.normal, trunkDir, trunkRoll);
    v.tangent.xyz = pitchDownwind(v.tangent.xyz,trunkDir,trunkRoll);
}
#endif
#if defined(QUENCH_STAGE_FRAGMENT)
QuenchSurface rainForestSurface(QuenchSurfaceInput i) {
    if (i.uv.x < -4.0) {
        i.uv.x += 6.0;
        QuenchSurface leaf = quenchStandardSurface(i);
        const float3 arm = quenchTexture1.Sample(quenchSampler1, i.uv).rgb;
        const float underside = i.front ? 0.0 : 1.0;
        leaf.occlusion = lerp(.80, 1.0, arm.r);
        leaf.roughness = lerp(.11 + .63 * arm.g, .41 + .48 * arm.g, underside);
        // Seen edge-on, the glossy cuticle would mirror the bright horizon as a thin white line; a real leaf's curl
        // scatters it (the same as the plain blades below).
        const float3 face = normalize(cross(ddx(i.world), ddy(i.world)));
        leaf.roughness = lerp(leaf.roughness, .85, smoothstep(.6, .95, 1.0 - abs(dot(face, i.view))));
        // The scanned lamina is dark forest green. Lift its linear reflectance in the coastal planting
        // and keep the scanned contrast of the lime midrib, mottled margins and lateral veins.
        leaf.albedo *= lerp(float3(1.95, 1.73, 1.50), float3(2.14, 1.98, 1.92), underside);
        const float3 map = quenchTexture2.Sample(quenchSampler2, i.uv).rgb;
        const float2 microSlope = map.rg * 2.0 - 1.0;
        const float3 reliefNormal = normalize(float3(microSlope * 1.38, map.b * 2.0 - 1.0));
        leaf.normal = quenchNormalFromMap(i, reliefNormal * .5 + .5);
        // Refracted skylight through mesophyll leaves the thicker, raised veins less translucent.
        const float relief = length(microSlope);
        const float transmission = lerp(.36, .18, saturate(3.0 * relief));
        leaf.emissive += leaf.albedo * quenchAmbient(-i.normal) * float3(.86, 1.0, .65) *
                         (transmission * (1.0 + .34 * underside));
        return leaf;
    }
    if (i.uv.x >= 300.0 && i.uv.x < 302.0) {
        // The scan runs along the leaf, with the midrib at v=0.5. All maps use the mesh UV gradients and
        // mip pyramid, including the simpler far mesh. Mip selection filters the ribs before they alias.
        i.uv.x -= 300.0;
        QuenchSurface leaf = quenchStandardSurface(i);
        const float3 arm = quenchTexture1.Sample(quenchSampler1, i.uv).rgb;
        const float underside = i.front ? 0.0 : 1.0;
        const float midrib = 1.0 - smoothstep(.012, .034 + min(.05, fwidth(i.uv.y)), abs(i.uv.y - .5));
        leaf.roughness = lerp(.16 + .68 * arm.g, .28 + .62 * arm.g, underside);
        leaf.albedo *= lerp(float3(.93, .98, .91), float3(1.15, 1.09, 1.15), underside);
        const float skyView = saturate(i.color.a);
        leaf.opacity = 1.0;
        leaf.occlusion = lerp(.82, 1.0, arm.r) * lerp(.53, 1.0, skyView);
        // A pinna is thin enough for the sky on its far side to pass through its mesophyll. The
        // central vascular bundle remains darker in transmission. The colour of the scan filters the light.
        float3 incoming = quenchAmbient(-i.normal);
        float sun = saturate(-dot(i.normal, quenchFrame.sunDir.xyz)) * quenchFrame.sunDir.w;
        if (sun > 0.0 && quenchFrame.cloudShadow.w > 0.0)
            sun *= quenchCloudShadow(quenchCloudShadowMap, quenchCloudShadowSampler, i.world);
        incoming += quenchFrame.sunColor.rgb * (sun / QUENCH_PI);
        leaf.emissive += incoming * leaf.albedo * float3(.32,.51,.22) *
                         (skyView * (1.0 - .54 * midrib) * lerp(.50,.87,underside));
        return leaf;
    }
    const bool stipe = i.uv.x >= 512.0;
    if (stipe) i.uv.x -= 512.0;
    QuenchSurface s = quenchStandardSurface(i);
    if (i.uv.x < -1.5 && quenchHasTexture(0)) {
        // Petioles and woody twigs share one draw with the leaflets around them.
        s.normal = i.normal;
        s.roughness = .74;
        s.albedo = i.color.rgb * (.77 + .29 * valueNoise(i.world.xz * 89.0 + i.world.y * 51.0));
        // Old bark is cracked into long ridges along the wood, with grey-green lichen in patches. The ridges run
        // up a standing trunk: the noise is stretched along y, and two oblique planes keep it unbroken around
        // the stem. A twig is too thin to cross a crack.
        const float2 a = float2(i.world.x * 31.0 + i.world.z * 19.0, i.world.y * 2.2);
        const float2 b = float2(i.world.z * 31.0 - i.world.x * 19.0, i.world.y * 2.2 + 17.0);
        // A crack follows the level line through the middle of the noise: long thin furrows, not spots.
        const float ridges = .5 * (valueNoise(a) + valueNoise(b));
        const float crack = smoothstep(.055, .015, abs(ridges - .5)) * (1.0 - abs(i.normal.y));
        const float lichen = smoothstep(.55, .75, valueNoise(i.world.xz * 2.3 + i.world.y * 1.7));
        s.albedo = lerp(s.albedo, float3(.30, .31, .25), .45 * lichen);
        s.albedo *= 1.0 - .55 * crack;
        s.roughness = lerp(.74, .9, crack);
        return s;
    }
    if (stipe) {
        // The red channel of the bark ARM scan measures the shaded recesses around the old leaf scars.
        // Water stays in the fibrous grooves while the proud cork ridges keep a broad reflection.
        const float cavity = quenchTexture1.Sample(quenchSampler1, i.uv).r;
        s.occlusion = cavity;
        const float groove = 1.0 - smoothstep(.78, .98, cavity);
        const float damp = quenchFrame.rain.w > 0.0 ? quenchWetnessAt(quenchCloudShadowMap, quenchCloudShadowSampler, i.world.xz).r : 0.0;
        s.albedo *= lerp(1.0, .75, damp * groove);
        s.roughness = lerp(s.roughness, min(s.roughness, .39), damp * groove);
        return s;
    }
    if (quenchHasTexture(0) && i.uv.x >= -1.5) {
        // Rachides, fruit and the fibrous crown share the leaflet draw and retain their own pigments.
        s.albedo = i.color.rgb;
        s.normal = i.normal;
        s.roughness = .68;
        return s;
    }
    const float thin = i.uv.x < -2.5 ? 1.0 : 0.0;
    if (thin > 0.0) {
        // The epidermis and its wax are attached to a *side* of the leaf, even as it flips in the wind.
        // Its top is darker and has a narrower wet glint. The lower cuticle is matt, paler and scatters
        // a little more light through the blade. Opposite-hemisphere irradiance follows the actual normal.
        const float underside = i.front ? 0.0 : 1.0;
        const float3 pigment = lerp(float3(.86, .90, .82), float3(1.21, 1.10, 1.18), underside);
        s.albedo *= lerp(1.0, pigment, thin);
        s.roughness = lerp(s.roughness, lerp(.31, .61, underside), thin);
        // Seen edge-on, a glossy blade mirrors the bright horizon as a thin white line. A real leaf's curl and
        // waviness scatter that light, so the gloss fades as the blade turns its edge to the eye.
        const float3 face = normalize(cross(ddx(i.world), ddy(i.world)));
        s.roughness = lerp(s.roughness, .85, smoothstep(.6, .95, 1.0 - abs(dot(face, i.view))));
        float3 transmitted = quenchAmbient(-i.normal);
        float direct = saturate(-dot(i.normal, quenchFrame.sunDir.xyz)) * quenchFrame.sunDir.w;
        if (direct > 0.0 && quenchFrame.cloudShadow.w > 0.0)
            direct *= quenchCloudShadow(quenchCloudShadowMap, quenchCloudShadowSampler, i.world);
        transmitted += quenchFrame.sunColor.rgb * (direct / QUENCH_PI);
        s.emissive += transmitted * s.albedo * float3(.31,.56,.21) * (thin * lerp(.78,1.16,underside));
    }
    return s;
}
#endif
#define QUENCH_SURFACE rainForestSurface
#define QUENCH_SURFACE_VERTEX windInLeaves
#include "quench/SurfaceEntries.hlsli"
