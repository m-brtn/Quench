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
    // A clipped hedge (Vegetation.cpp, HedgeModule) does not lean: its hull (uv.x in [400, 500)) stands still, and its
    // leaves (colour alpha in [2, 3)) and shoots (wood with uv.y in [2, 3)) flutter by 2 cm at most times how freely
    // they move (the code less 2), across the wind and a little downwind, so the modules never open a gap.
    if (v.uv.x >= 400.0 && v.uv.x < 500.0) return;
    const bool hedgeLeaf = v.uv.x < -4.0 && v.color.a >= 2.0 && v.color.a < 4.0;
    const bool hedgeShoot = v.uv.x >= -4.0 && v.uv.x < -1.5 && v.uv.y >= 2.0;
    if (hedgeLeaf || hedgeShoot) {
        const float freedom = hedgeLeaf ? v.color.a - 2.0 : v.uv.y - 2.0;
        if (hedgeLeaf) v.color.a = 1.0;
        const float2 wind = inst.custom.zw;
        const float speed = length(wind);
        if (speed < 0.001) return;
        float3 down = mul(transpose((float3x3)inst.model), float3(wind.x, 0, wind.y));
        down.y = 0.0;
        down /= max(0.001, length(down));
        const float3 across = float3(-down.z, 0.0, down.x);
        const float t = quenchFrame.windTime.x;
        const float phase = dot(v.position, float3(9.1, 6.3, 7.7));
        const float a = sin(6.2831853 * frac(t * 2.7) + phase) + .55 * sin(6.2831853 * frac(t * 4.3) - 1.7 * phase);
        const float b = sin(6.2831853 * frac(t * 3.4) + 1.3 * phase + 2.0);
        const float reach = .022 * min(speed / 9.0, 1.8) * freedom;
        v.position += reach * (across * a + float3(0, .45 * b, 0) + down * (.5 + .2 * a));
        return;
    }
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
        // The court's flowering plants and banana clumps (Vegetation.cpp, kFlexible) carry their weight plus one:
        // light stalks and twigs that whip and toss in the gusts about the lean, and leaves that flutter on them.
        const bool flexible = scannedLeaf ? (leafWeight >= 1.0 && leafWeight < 2.0) : (v.uv.y >= 1.0 && v.uv.y < 2.0);
        if (flexible) {
            const float w = scannedLeaf ? leafWeight - 1.0 : v.uv.y - 1.0;
            if (!scannedLeaf) v.uv.y = w;
            const float3 p0 = v.position;
            const float lean = min(0.33, speed * 0.013) * w;
            // The phase drifts smoothly across the plan (about a radian over 0.3 m), so neighbouring stalks sway out of step
            // and no part of a leaf is torn from the next.
            const float phase = seed + dot(p0.xz, float2(2.3, 3.1));
            const float strength = min(1.6, speed / 12.0);
            const float whip = (sin(6.2831853 * frac(t * 0.83) + phase) + .6 * sin(6.2831853 * frac(t * 1.37) + 1.9 * phase)) *
                               (.085 * strength * w);
            const float toss = sin(6.2831853 * frac(t * 1.11) + 2.3 * phase) * (.06 * strength * w);
            const float2 crossDir = float2(-leafDir.y, leafDir.x);
            v.position = pitchDownwind(v.position, leafDir, lean + whip);
            v.normal = pitchDownwind(v.normal, leafDir, lean + whip);
            v.tangent.xyz = pitchDownwind(v.tangent.xyz, leafDir, lean + whip);
            v.position = pitchDownwind(v.position, crossDir, toss);
            v.normal = pitchDownwind(v.normal, crossDir, toss);
            v.tangent.xyz = pitchDownwind(v.tangent.xyz, crossDir, toss);
            // Leaves and petals flutter on their own, faster, each by where it is.
            const float flutter = (.016 * strength) * w * w;
            const float f = sin(6.2831853 * frac(t * 3.1) + dot(p0, float3(23.0, 17.0, 29.0)));
            v.position += flutter * float3(.6 * crossDir.x * f, f, .6 * crossDir.y * f);
            return;
        }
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
// Where each scanned leaflet of the atlas has its base and its tip (Vegetation.cpp, kPrints; units of 500 texels).
static const float4 kHedgePrints[4] = {float4(143.0, 188.0, 99.5, 24.5) / 500.0, float4(147.0, 187.0, 227.0, 77.5) / 500.0,
                                       float4(141.0, 191.0, 23.0, 198.0) / 500.0,
                                       float4(367.5, 152.0, 305.0, 23.0) / 500.0};

float4 hedgeHash(float2 c) {
    float4 p = frac(c.xyxy * float4(.1031, .1030, .0973, .1099));
    p += dot(p, p.wzxy + 33.33);
    return frac((p.xxyz + p.yzzw) * p.zywx);
}

// The hull of a clipped hedge, painted with its outermost leaves: in cells of 3 cm on the plane across the largest
// component of the normal (its edge ragged at the arrises), each cell carries a leaf of the scanned atlas 5.5 to
// 7 cm long, turned (on a face most of them point up), tilted out at its tip and cupped, and over its neighbours'
// or under them by a random rank; the lower ones are darker. Between them lies the dark inside of the hedge. Where a
// pixel covers most of a cell, the leaves fade to their mean, so a far hedge does not sparkle.
QuenchSurface hedgeHullSurface(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    const float3 n = i.normal;
    const float3 an = abs(n);
    const float ragged = .22 * (valueNoise(i.world.xz * 19.0 + i.world.y * 13.0) - .5);
    const bool flat = an.y + ragged > max(an.x, an.z);
    const float3 A = flat || an.z >= an.x ? float3(1, 0, 0) : float3(0, 0, 1);
    const float3 B = flat ? float3(0, 0, 1) : float3(0, 1, 0);
    const float kCell = .03;
    const float2 q = float2(dot(i.world, A), dot(i.world, B)) / kCell;
    const float3 wx = ddx(i.world), wy = ddy(i.world);
    const float2 qx = float2(dot(wx, A), dot(wx, B)) / kCell, qy = float2(dot(wy, A), dot(wy, B)) / kCell;
    const float footprint = sqrt(length(qx) * length(qy));
    const float2 cell = floor(q);
    float best = -1.0, bt = 0.0, bAcross = 0.0, bLen = 1.0, bAngle = 0.0;
    float2 bCell = cell;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            const float2 c = cell + float2(x, y);
            const float4 h = hedgeHash(c);
            const float2 d = q - (c + .15 + .7 * h.xy);
            const float angle = flat ? h.z * 6.2831853 : 1.5707963 + (h.z - .5) * 3.2;
            float sn, cs;
            sincos(angle, sn, cs);
            const float len = 1.85 + .4 * h.w;
            const float t = (d.x * cs + d.y * sn) / len + .5;
            const float across = d.y * cs - d.x * sn;
            const float hw = .25 * len * pow(max(sin(3.14159265 * t), 0.0), .7) * (1.0 - .2 * t);
            const float layer = frac(h.w * 7.13 + h.x * 3.71 + h.y * 1.37);
            if (t > 0.0 && t < 1.0 && abs(across) < hw && layer > best) {
                best = layer;
                bt = t;
                bAcross = across;
                bLen = len;
                bAngle = angle;
                bCell = c;
            }
        }
    }
    const float3 lift = float3(2.3, 2.05, 1.75);
    float3 albedo, normal = n;
    float roughness, occlusion;
    if (best >= 0.0) {
        const float4 h = hedgeHash(bCell * 1.37 + 71.3);
        const float4 print = kHedgePrints[min(3, int(h.x * 4.0))];
        const float2 spine = print.zw - print.xy, side = float2(-spine.y, spine.x);
        float sn, cs;
        sincos(bAngle, sn, cs);
        // The hull's leaves are wider than the leaflets of the scan: their across is drawn from 0.4 of it.
        const float k = .4 / bLen;
        const float2 uv = print.xy + spine * bt + side * (bAcross * k);
        const float2 along2 = float2(cs, sn), across2 = float2(-sn, cs);
        const float2 gx = spine * (dot(qx, along2) / bLen) + side * (dot(qx, across2) * k);
        const float2 gy = spine * (dot(qy, along2) / bLen) + side * (dot(qy, across2) * k);
        const float3 arm = quenchTexture1.SampleGrad(quenchSampler1, uv, gx, gy).rgb;
        albedo = quenchTexture0.SampleGrad(quenchSampler0, uv, gx, gy).rgb * lift * i.color.rgb * lerp(.7, 1.0, best);
        // A leaf turns its upper side out and up to the light, and its blade is cupped about the midrib.
        const float3 along = A * cs + B * sn, across = B * cs - A * sn;
        const float cup = bAcross / (.25 * bLen);
        normal = normalize(n + along * (.1 + .35 * h.y) + across * ((h.z - .5) * .7 + .45 * cup));
        roughness = lerp(.38, .78, arm.g);
        occlusion = lerp(.72, 1.0, best) * lerp(.85, 1.0, arm.r);
    } else {
        albedo = i.color.rgb * float3(.020, .032, .014) * (.6 + .8 * valueNoise(q * .37));
        roughness = .9;
        occlusion = .45;
    }
    // Where single leaves fade, clusters of them about a hand across still show: lighter, upturned ones and darker
    // hollows between them; much farther off these fade too, to the leaves' mean.
    const float far = smoothstep(.3, 1.0, footprint), farther = smoothstep(1.2, 4.0, footprint);
    const float2 qc = q / 3.0;
    const float c0 = valueNoise(qc), cx = valueNoise(qc + float2(.35, 0.0)), cy = valueNoise(qc + float2(0.0, .35));
    const float cluster = lerp(c0, .5, farther);
    const float3 clusterNormal = normalize(n + (A * (c0 - cx) + B * (c0 - cy)) * (2.2 * (1.0 - farther)));
    const float3 mean = quenchTexture0.SampleLevel(quenchSampler0, float2(.228, .195), 3.0).rgb * lift * i.color.rgb;
    const float3 clustered = (mean * .94 + i.color.rgb * float3(.006, .009, .004)) * lerp(.64, 1.3, cluster);
    // Patches of a few decimetres where the growth is denser and lighter or thinner and darker.
    const float patch = valueNoise(float2(dot(i.world, A), dot(i.world, B)) * 2.1 + 5.3) +
                        .5 * valueNoise(float2(dot(i.world, A), dot(i.world, B)) * 5.3 - 2.1);
    s.albedo = lerp(albedo, clustered, far) * lerp(float3(.8, .82, .86), float3(1.14, 1.12, 1.02), saturate(patch / 1.5));
    s.normal = normalize(lerp(normal, clusterNormal, far));
    // Under the drawn-in foot, where the hull faces down over the coping, the hedge is only its dark inside: the
    // painted leaves would be stretched there.
    // Its bare base is old wood and a few inner leaves, dark green to brown, not black.
    const float under = smoothstep(-.25, -.55, n.y);
    const float bare = valueNoise(i.world.xz * 23.0 + i.world.y * 7.0);
    s.albedo = lerp(s.albedo, lerp(float3(.045, .052, .026), float3(.060, .045, .028), bare), under);
    // Leaves at every angle scatter the sky's image: seen at a grazing angle the hull is as rough as a lawn.
    const float grazing = smoothstep(.45, .9, 1.0 - abs(dot(n, i.view)));
    s.roughness = lerp(lerp(roughness, .8, far), .92, grazing);
    s.occlusion = max(lerp(occlusion, .8, far), .55 * (1.0 - under));
    // The outermost leaves of a clipped hedge are lit by the sky through those around them (as the scanned leaves'
    // translucency below), which no occlusion of the hull takes away: a face in shade stays a mid green.
    s.emissive += s.albedo * (quenchAmbient(n) * .16 + quenchAmbient(-n) * float3(.86, 1.0, .65) * .10) * (1.0 - under);
    s.metallic = 0.0;
    s.opacity = 1.0;
    return s;
}

QuenchSurface rainForestSurface(QuenchSurfaceInput i) {
    if (i.uv.x >= 400.0 && i.uv.x < 500.0) return hedgeHullSurface(i);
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
    if (i.uv.x >= -4.0 && i.uv.x < -3.5) {
        // A petal (Vegetation.cpp, kPetal, petalCode): its clean colour is the vertex colour times the instance's
        // tint; uv.x less kPetal is a fifth of where across the petal the point lies, and the colour's alpha packs how
        // open to the sky the flower is (in twelfths) with how far along its petal the point lies. Faint veins fan out
        // along it, its edge is a little paler; it is satin rather than glossy, paler and matt underneath. A flower
        // inside a bush takes less of the sky, and less of the light through it, than one on its top.
        const float packed = i.color.a * 4.0;
        const float level = floor(packed + .002);
        const float sky = saturate(level / 12.0);
        const float along = saturate((packed - level) / .96);
        const float acrossPetal = (i.uv.x + 3.75) * 5.0;
        s.opacity = 1.0;
        const float veinAt = acrossPetal * 4.5 + .5;
        const float veinWidth = max(fwidth(veinAt), 1e-4);
        const float vein = smoothstep(.36 - veinWidth, .5, abs(frac(veinAt) - .5)) * (1.0 - smoothstep(.3, .8, veinWidth)) *
                           smoothstep(.12, .35, along) * (1.0 - smoothstep(.8, 1.0, along));
        s.albedo *= 1.0 - .2 * vein;
        s.albedo = lerp(s.albedo, s.albedo + .03 * (1.0 - s.albedo), smoothstep(.78, 1.0, along));
        const float underside = i.front ? 0.0 : 1.0;
        s.albedo *= lerp(1.0, 1.06, underside);
        s.roughness = lerp(.7, .76, underside);
        const float3 face = normalize(cross(ddx(i.world), ddy(i.world)));
        s.roughness = lerp(s.roughness, .85, smoothstep(.6, .95, 1.0 - abs(dot(face, i.view))));
        s.occlusion = lerp(.3, 1.0, sky);
        float3 through = quenchAmbient(-i.normal) * lerp(.25, 1.0, sky);
        float direct = saturate(-dot(i.normal, quenchFrame.sunDir.xyz)) * quenchFrame.sunDir.w;
        if (direct > 0.0 && quenchFrame.cloudShadow.w > 0.0)
            direct *= quenchCloudShadow(quenchCloudShadowMap, quenchCloudShadowSampler, i.world);
        through += quenchFrame.sunColor.rgb * (direct * sky * sky / QUENCH_PI);
        s.emissive += through * s.albedo * .16;
        return s;
    }
    if (i.uv.x >= -3.5 && i.uv.x < -3.02) {
        // A banana's lamina (Vegetation.cpp, kBananaLamina): uv.x carries the count of lateral veins from the
        // leaf's base, along lines that leave the midrib obliquely toward the tip (the leaf tears along them). Fine
        // parallel veins about a centimetre apart, every fourth a little stronger, ridge and darken the blade; they
        // fade where a pixel covers several. Satin above, matt and paler below; the light through it is held under
        // what the sunlit side of a hedge sends back.
        const float veins = (i.uv.x + 3.48) * 1000.0;
        const float width = max(fwidth(veins), 1e-4);
        const float minor = min(frac(veins), 1.0 - frac(veins));
        const float major = min(frac(veins / 4.0), 1.0 - frac(veins / 4.0)) * 4.0;
        const float seen = 1.0 - smoothstep(.3, .8, width);
        const float ribbed = seen * saturate(.5 * (1.0 - smoothstep(.0, .14 + width, minor)) +
                                           .5 * (1.0 - smoothstep(.0, .2 + width, major)));
        const float underside = i.front ? 0.0 : 1.0;
        s.albedo *= lerp(1.0, float3(1.24, 1.16, 1.22), underside) * (1.0 - .12 * ribbed);
        const float3 face = normalize(cross(ddx(i.world), ddy(i.world)));
        const float3 ridge = normalize(face - dot(face, i.normal) * i.normal + 1e-4);
        s.normal = normalize(i.normal + ridge * (.08 * seen * (frac(veins) - .5)));
        s.roughness = lerp(.42, .64, underside);
        s.roughness = lerp(s.roughness, .85, smoothstep(.6, .95, 1.0 - abs(dot(face, i.view))));
        float3 transmitted = quenchAmbient(-i.normal);
        float direct = saturate(-dot(i.normal, quenchFrame.sunDir.xyz)) * quenchFrame.sunDir.w;
        if (direct > 0.0 && quenchFrame.cloudShadow.w > 0.0)
            direct *= quenchCloudShadow(quenchCloudShadowMap, quenchCloudShadowSampler, i.world);
        transmitted += quenchFrame.sunColor.rgb * (direct / QUENCH_PI);
        s.emissive += transmitted * s.albedo * float3(.17, .24, .10) * (1.0 - .5 * ribbed) * lerp(.8, 1.0, underside);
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
