// The demo's plants (sections/WeatherSection.cpp): grass, bushes and trees that sway in the weather's wind
// (quench/Wind.hlsli), lit by the engine's standard shading. InstanceDesc::custom: x the plant's height (m), y its
// stiffness, z its leaves' flutter (m), w 1 for a patch of grass (each blade turns about the ground below it), 0 for
// one plant, [-1.75,-0.75] for palms and [-3,-2] for hardwoods. Each range encodes individual growth.
// Palms use custom.yz for stem and frond wind speeds filtered by WaterSection.

#define QUENCH_SURFACE_BACKLIGHT quenchMaterial.params[0].x
#include "quench/Surface.hlsli"
#include "quench/Wind.hlsli"

void plantSway(inout QuenchVertexIn v, InstanceData instance) {
    // Potted plants use custom.rgb for corolla colour.
    if (instance.custom.w == -0.25) {
        quenchWindSwayAbout(v.position, v.normal, instance, float3(0,0,0), 0.47, 5.2, 0.0);
        return;
    }
    // A slope batch stores the root elevation of each blade in UV.y.
    const float baseHeight = instance.custom.w > 1.5 ? v.uv.y : 0.0;
    const float3 root = instance.custom.w > 0.5 ? float3(v.position.x, baseHeight, v.position.z) : float3(0.0, 0.0, 0.0);
    // Use the same continuous deformation on trunk, forks and leaf sprays.
    // The local frame and seed are fixed even with the wind stopped.
    const bool palm = instance.custom.w < -0.5 && instance.custom.w > -1.9;
    const bool isBlade = v.color.a < 0.97;
    if (instance.custom.w < -0.5) {
        const float seed = -instance.custom.w - (palm ? 0.75 : 2.0);
        const float3 p = v.position;
        const float h = saturate(p.y * 0.113);
        const float2 bias = float2(seed-0.5,frac(7.31*seed)-0.5);
        const float lean = dot(p.xz,bias);
        v.position.xz += bias*h*h*(palm ? 3.5 : 2.16);
        if (palm && isBlade) {
            // Variation belongs to the palm and its rib, independent of weather time.
            // Drying reaches exposed pinnae before the midrib. Leave some palms green.
            const float stress = frac(seed*19.73);
            const float t = v.uv.y;
            const float age = v.color.a / 0.94;
            const float salt = 0.06*sin(dot(v.tangent.xz,float2(17,31))+seed*41.0);
            const bool fan = v.uv.x < 0.0;
            const float damage = age + (fan ? 0.21 : 0.37)*(stress-0.58) + salt;
            const float rim = fan ? smoothstep(0.43,1.0,t) : abs(2.0*v.uv.x-1.0);
            const float dry = damage + 0.24*(t-0.45) + 0.085*rim*t;
            const float fade = smoothstep(0.704,0.945,dry);
            const float3 straw = float3(0.49,0.326,0.062)*(0.87+salt);
            const float3 brown = float3(0.137,0.081,0.031);
            // Fans keep the green spine as the thinner edges turn ochre.
            const float3 old = fan ? lerp(float3(0.304,0.214,0.074),brown,smoothstep(0.86,1.07,dry))
                                   : lerp(straw,brown,smoothstep(0.969,1.19,dry));
            v.color.rgb = lerp(v.color.rgb,old*(0.66+0.43*t),fade);
            v.color.a = 1.0;
            v.position.y -= 0.92*t*t*smoothstep(0.71,1.11,damage);
        }
        if (!palm) {
            v.position.xz += h * lean * float2(-bias.y,bias.x)*0.82;
            v.position.y += h*(lean*0.41 + 0.24*sin(p.x*1.4+p.z+seed*9.1));
        }
    }
    // Anchor the fork's planar grain before applying the gust.
    if (instance.custom.w <= -2.0 && v.uv.x < -1.5)
        v.uv = mul((float3x3)instance.model,v.position).xz - float2(32,0);
    if (quenchFrame.windSpeed.x <= 0.0) return;
    // Keep the expensive eddies near the viewer. Use the same distance at
    // the foot of the stem for the crown, branches and all their shadows.
    const float3 base = mul(instance.model, float4(root,1)).xyz;
    const float height = instance.custom.x;
    const float3 eye = base - quenchFrame.cameraPos.xyz;
    const float farWind = instance.custom.w < -0.5 ? smoothstep(6400.0,19600.0,dot(eye,eye)) : 0.0;
    float2 wind = quenchFrame.windAir.zw;
    if (!palm) {
        const float3 rest = v.position;
        const float3 normal = v.normal;
        [branch] if (farWind < 1.0)
            quenchWindSwayAbout(v.position, v.normal, instance, root, height, instance.custom.y, instance.custom.z);
        [branch] if (farWind > 0.0) {
            // A broad gust travels with the same air as the near field.
            const float gust = sin(dot(base.xz - 0.6*quenchFrame.windAir.xy,wind)*0.079);
            const float speed = quenchFrame.windSpeed.x * quenchWindProfile(base.y+height,quenchFrame.windSpeed.y);
            const float lean = min(0.47,0.08*speed*(1.0+0.29*gust*quenchFrame.windSpeed.z)/max(0.1,instance.custom.y));
            float3 p = mul((float3x3)instance.model,rest);
            const float angle = lean*saturate(p.y/max(height,0.01));
            const float along = dot(p.xz,wind);
            p.xz += wind*(p.y*angle-0.5*angle*angle*along);
            p.y -= angle*(along+0.5*angle*p.y);
            v.position = lerp(v.position,mul(p,(float3x3)instance.normalMatrix),farWind);
            v.normal = lerp(v.normal,normal,farWind);
        }
        return;
    }
    [branch] if (farWind < 1.0) {
        const QuenchWind air = quenchWindAt(base + float3(0,height,0));
        const float2 flow = air.mean.xz + air.gust.xz;
        wind = lerp(flow/max(0.001,length(flow)),wind,farWind);
        wind /= max(0.001,length(wind));
    }
    const float2 crossWind = float2(-wind.y,wind.x);
    float3 offset = mul((float3x3)instance.model,v.position);
    float3 n = mul((float3x3)instance.normalMatrix,v.normal);
    // Rotate the stem and the attached crown together. The stem UVs carry
    // the height on the bark scan, never the freedom of a leaf.
    const float bend = min(0.32,0.010*instance.custom.y)*saturate(offset.y/height);
    const float c = cos(bend), s = sin(bend);
    float2 along = float2(dot(offset.xz,wind),dot(n.xz,wind));
    float2 vertical = float2(offset.y,n.y);
    float2 delta = vertical*s + along*(c-1.0);
    offset.xz += wind*delta.x;
    n.xz += wind*delta.y;
    offset.y = vertical.x*c-along.x*s;
    n.y = vertical.y*c-along.y*s;
    if (v.uv.y > 0.0 && isBlade) {
        // The slow roll travels down the rib. The faster tip response
        // changes sign across it, twisting the two margins in opposite ways.
        const float t = quenchFrame.windTime.x;
        const float r = v.uv.y;
        // Both sides meet at the petiole and at the tip of a fan segment.
        const float u = saturate((r-0.43)/0.57);
        const float rim = v.uv.x < 0.0 ? (v.uv.x+1.5)*u*(1.0-u)*2.0 : v.uv.x*2.0-1.0;
        const float2 side = mul((float3x3)instance.model,v.tangent.xyz).xz;
        const float2 rib = side / max(length(side),0.001);
        const float crossFlow = dot(rib,wind);
        const float windward = saturate(-dot(rib,crossWind));
        const float phase = dot(base.xz,float2(0.37,0.28))+4.7*crossFlow-1.5*r;
        const float slow = sin(6.2831853*frac(t*0.50)+phase)+0.38*sin(6.2831853*frac(t*0.875)-1.7*phase);
        const float flick = sin(6.2831853*frac(t*2.25)+phase*2.9-5.0*r)
                          + 0.5*sin(6.2831853*frac(t*3.5)-phase-11.0*r);
        const float load = min(instance.custom.z/15.0,1.55)*r*(0.39+0.61*r);
        const float roll = load*(crossFlow*(0.41+0.16*slow)+0.15*flick);
        offset.xz += height*load*(wind*(0.067+0.031*slow)+crossWind*crossFlow*0.048);
        offset.y += height*(load*(0.047*windward+0.021*slow)+0.06*rim*roll);
        n.xz -= n.y*(rib*roll+wind*(0.32*load*slow));
        n.y += dot(n.xz,rib)*roll;
    }
    v.position = mul(offset,(float3x3)instance.normalMatrix);
    v.normal = mul(n,(float3x3)instance.model);
}

// A cutout stores the coordinates on each individual blade in RG.
// Sample the scan through its own gradients, retaining the cutout's holes.
#if defined(QUENCH_STAGE_FRAGMENT)
#include "IslandShade.hlsli"
QuenchSurface foliage(QuenchSurfaceInput i) {
    const bool trunk = quenchMaterial.params[0].z > 1.5;
    if (trunk) i.uv.y *= 0.65;
    QuenchSurface s = quenchStandardSurface(i);
    if (i.custom.w > 1.1) s.normal.y = abs(s.normal.y);
    if (quenchMaterial.params[0].y > 2.5 && i.uv.x < -0.5) {
        // The hibiscus of Serein Baths. Fade its radial veins at distance.
        if (i.uv.x > -3.5) s.albedo *= i.custom.rgb;
        if (i.uv.x > -2.75) {
            const float along = i.uv.y;
            const float rib = (i.uv.x+1.6)*4.5;
            const float width = fwidth(rib);
            const float vein = (1.0-smoothstep(0.0,0.14+width,abs(frac(rib+0.5)-0.5)))*
                               (1.0-smoothstep(0.24,0.77,width))*smoothstep(0.12,0.35,along);
            s.albedo *= 1.0-0.21*vein;
            s.albedo = lerp(s.albedo,1.0,0.038*smoothstep(0.78,1.0,along));
            s.roughness = i.front ? 0.69 : 0.78;
            s.emissive += s.albedo*quenchFrame.skyAmbient.rgb*0.16;
        }
    } else if (trunk) {
        const float3 bark = quenchTexture0.Sample(quenchSampler0,i.uv).rgb;
        const float3 arm = quenchTexture1.Sample(quenchSampler1,i.uv).rgb;
        s.albedo = bark * (0.45+2.35*i.color.rgb);
        s.roughness = 0.38+0.58*arm.g;
        s.occlusion *= 0.54+0.46*arm.r;
    } else if (quenchMaterial.params[0].z > 0.5) {
        if (i.custom.w <= -2.0 && i.uv.x < -1.5) {
            // Blend bark and relief across the crotch without a polar seam.
            const float3 p = float3(i.uv.x, i.world.y, i.uv.y) * float3(1.81,1.18,1.81);
            float3 w = i.normal * i.normal;
            w *= w*w;
            w /= w.x+w.y+w.z;
            float3 bark = w.x * quenchTexture0.Sample(quenchSampler0,p.zy).rgb
                        + w.y * quenchTexture0.Sample(quenchSampler0,p.xz).rgb
                        + w.z * quenchTexture0.Sample(quenchSampler0,p.xy).rgb;
            float2 x = quenchTexture2.Sample(quenchSampler2,p.zy).rg-0.5;
            float2 y = quenchTexture2.Sample(quenchSampler2,p.xz).rg-0.5;
            float2 z = quenchTexture2.Sample(quenchSampler2,p.xy).rg-0.5;
            float3 tilt = float3(z.x*w.z+y.x*w.y,-x.y*w.x-z.y*w.z,x.x*w.x-y.y*w.y);
            s.normal = normalize(i.normal + (tilt-i.normal*dot(tilt,i.normal))*1.36);
            const float2 cambium = (p.xz+float2(0.41,-0.73)*p.y)*3.81;
            const float3 crust = quenchTexture0.Sample(quenchSampler0,cambium).rgb;
            s.albedo = bark * i.color.rgb * (0.54+1.04*crust);
        }
        const float grain = valueNoise(float2(dot(i.normal.xz,float2(21.6,-32.4)),i.world.y*8.0));
        s.albedo *= 0.79+0.42*grain;
    } else if (quenchMaterial.params[0].w > 0.5 && quenchHasTexture(1)) {
        const bool individual = quenchMaterial.params[0].y > 1.5;
        const bool broad = quenchMaterial.params[0].y > 0.5;
        const bool fan = quenchMaterial.params[0].y < -0.5;
        const float3 mask = quenchTexture0.Sample(quenchSampler0,i.uv).rgb;
        const float2 blade = individual ? i.uv : fan ? float2(saturate((i.uv.y-0.43)/0.57),i.uv.x+2.0) : mask.rg;
        // First Pachira print in Serein Baths. Stay inside its tapered edge.
        const float2 axis = float2(-43.5,-163.5)/500.0;
        const float across = (blade.y-0.5)*4.0*blade.x*(1.0-blade.x);
        const float2 print = float2(143,188)/500.0+axis*(0.08+0.84*blade.x)+float2(-axis.y,axis.x)*across*0.19;
        const float2 uv = broad ? print : blade;
        const float3 colour = quenchTexture1.Sample(quenchSampler1,uv).rgb;
        const float3 relief = quenchTexture2.Sample(quenchSampler2,uv).rgb;
        const float detail = 1.0-smoothstep(0.14,0.65,length(fwidth(blade)));
        const float3 neutral = broad ? float3(0.051,0.105,0.021) : float3(0.099,0.153,0.024);
        const float3 pigment = clamp(colour/neutral,0.31,1.89);
        const float3 tone = lerp(float3(1,1,1),pigment,detail*(broad ? 0.52 : 0.68));
        const float light = individual ? 1.0 : broad ? mask.b*mask.b*2.69 : (fan ? 0.96 : mask.b*mask.b);
        s.albedo = i.color.rgb * quenchMaterial.baseColor.rgb * light * tone;
        const float2 tilt = (relief.rg-0.5)*1.58+float2(0.37*(blade.y-0.5),0.24*(blade.x-0.5));
        s.normal = quenchNormalFromMap(i,float3(0.5+tilt*detail,1.0));
        s.roughness = lerp(0.72,0.63+0.18*abs(blade.y-0.5),detail);
        if (broad && !individual) s.albedo *= lerp(float3(0.86,0.93,1.06),float3(1.34,1.16,0.91),smoothstep(0.45,0.72,mask.b));
    }
    if (quenchMaterial.params[0].w > 0.5) {
        const float visible = islandShade(i.world);
        s.occlusion *= 0.39 + 0.61 * visible;
        if (i.custom.w < -0.5 && quenchMaterial.params[0].z < 0.5) {
            // Cool skylight in sheltered foliage, strongest at the base.
            const float shelter = (1.0-visible)*saturate(0.79-0.46*s.normal.y);
            s.albedo *= lerp(float3(1,1,1),float3(0.76,0.89,1.13),shelter);
        }
    }
    return s;
}
#endif
#define QUENCH_SURFACE foliage
#define QUENCH_SURFACE_VERTEX plantSway
#include "quench/SurfaceEntries.hlsli"
