// Marine finishes, channel markers and a sand cay.
#define QUENCH_SURFACE_SUN_FILTER lagoonShadow
#include "quench/Surface.hlsli"

#if defined(QUENCH_STAGE_FRAGMENT)
#if !QUENCH_SURFACE_HIT
// On submerged sand the short waves spread the projected shadow. Sample the
// obstruction at the waterline so a wide filter cannot pick up the bed itself.
// Mix the sun's refracted path with the sky directly overhead under a hull.
float lagoonShadow(QuenchSurfaceInput i, float visibility) {
    const float depth = quenchMaterial.params[0].w - i.world.y;
    const float range = distance(quenchFrame.cameraPos.xyz, i.world);
    [branch] if (i.custom.x <= 0.0 || quenchMaterial.params[0].z <= 0.0 || depth < 0.08 || depth > 9.0 ||
                 range >= 105.0 || quenchFrame.shadowParams.x <= 0.0) return visibility;
    const float3 L = quenchFrame.sunDir.xyz;
    const float2 shift = L.xz * (depth * rsqrt(1.333*1.333 - dot(L.xz,L.xz)));
    const float spread = min(1.4, 0.2+0.36*depth);
    const float3 surface = i.world + float3(0,depth,0);
    QuenchShadowCoord sc;
    if (!quenchShadowCoord(surface, float3(0,1,0), sc)) return visibility;
    const float4x4 vp = quenchFrame.shadowViewProj[int(sc.layer)];
    float lit = 0.0;
    [unroll] for (int j=0;j<12;++j) {
        const float angle = 2.4*j;
        const float2 offset = shift*(j%3==0 ? 1.0 : 0.12) +
            float2(cos(angle),sin(angle))*(spread*sqrt((j+0.5)/12.0));
        const float3 delta = mul(vp,float4(offset.x,0,offset.y,0)).xyz;
        lit += quenchShadowTap(quenchShadowMap,quenchShadowSampler,
                               sc.uv+delta.xy*float2(0.5,-0.5), sc.layer, sc.z+delta.z);
    }
    const float mixIn = smoothstep(0.08,0.55,depth)*(1.0-smoothstep(6.0,9.0,depth))*
                        (1.0-smoothstep(66.0,105.0,range))*(1.0-sc.fade);
    return lerp(visibility, 0.11+0.89*lit/12.0, mixIn*0.94);
}
#endif

// 1 where a pattern of this size (m) shows at a pixel that covers w (m) of the ground, 0 where it would alias.
float sandShows(float size, float w) { return 1.0 - smoothstep(0.3 * size, 0.8 * size, w); }

// The ripple marks' height, 0..1: ridges 0.4 m apart that follow the coast, bent and in patches.
float sandRipples(float2 xz) {
    const float2 fromMiddle = (xz - quenchMaterial.params[0].xy) / float2(max(quenchMaterial.params[0].z, 1e-3), 1.0);
    const float bend = valueNoise(xz * 0.31) * 2.9 + valueNoise(xz * 1.25 + 7.0) * 0.6;
    const float ridge = 0.5 + 0.5 * sin(6.2831853 * (length(fromMiddle) / 0.4 + bend));
    return ridge * ridge * (3.0 - 2.0 * ridge);
}

// Interpolate adjacent slices of a rotated lattice. A single projection
// leaves long parallel streaks on faces seen at a grazing angle.
float stoneNoise(float3 p) {
    const float3 q = p - (2.0/3.0)*(p.x+p.y+p.z);
    const float2 a = q.xy + floor(q.z)*float2(37,71);
    return lerp(valueNoise(a),valueNoise(a+float2(37,71)),smoothstep(0.0,1.0,frac(q.z)));
}

// A height gradient in the tangent plane of the surface.
QuenchSurface relief(QuenchSurface s, float3 p, float height) {
    const float3 dx = ddx(p), dy = ddy(p);
    const float3 u = cross(dy, s.normal), v = cross(s.normal, dx);
    const float det = dot(dx,u);
    const float3 grad = (ddx(height)*u + ddy(height)*v) * (sign(det)/max(1e-8,abs(det)));
    s.normal = normalize(s.normal - grad * rsqrt(1.0 + dot(grad,grad)));
    return s;
}

QuenchSurface marker(QuenchSurface s, QuenchSurfaceInput i) {
    const float z=(i.color.a-0.5)/0.61;
    const float3 p=float3(i.uv.x-0.76*z,i.uv.y,z);
    const float3 q=p+float3(i.custom.x,0,0);
    const float w=max(length(ddx(p)),length(ddy(p)));
    const float bloom=stoneNoise(q*5.7);
    const float chip=stoneNoise(q*28.0);
    const float speck=(stoneNoise(q*142.0)-0.5)*sandShows(0.022,w);
    const float seam=min(abs(p.y-0.432),min(abs(p.y-0.235),abs(p.y-1.42)));
    const float drips=stoneNoise(q*float3(33,3,33));
    const float rust=smoothstep(0.65,0.82,0.35*bloom+0.4*chip+0.25*drips+0.42*speck+0.26*exp(-seam*22.0));
    const float salt=smoothstep(0.51,0.91,bloom+0.43*speck)*saturate(s.albedo.r*2.7);
    const float scuff=smoothstep(0.80,1.03,chip+speck+0.1*drips);
    const float tide=p.y+0.12*(chip-0.5)+0.085*speck+0.06*(bloom-0.5);
    const float fouled=1.0-smoothstep(0.047,0.119,tide);
    s.opacity=1.0;
    s.albedo=lerp(s.albedo,float3(0.66,0.44,0.27),salt*0.37);
    s.albedo=lerp(s.albedo,float3(0.116,0.049,0.021),rust);
    s.albedo=lerp(s.albedo,float3(0.23,0.21,0.18),scuff*0.73);
    s.albedo=lerp(s.albedo,float3(0.063,0.071,0.034)+0.28*scuff,fouled*0.89);
    s.albedo*=0.56+0.32*drips+0.38*bloom+0.5*speck;
    s.roughness=lerp(0.49+0.26*rust,0.27,fouled);
    s.occlusion=1.0-0.54*exp(-seam*42.0);
    return relief(s,i.world,0.0016*chip+0.0007*speck-0.0011*rust+fouled*scuff*0.003);
}

QuenchSurface lightStation(QuenchSurface s, QuenchSurfaceInput i, float material) {
    if (material > 6.5) {
        const float reach = i.uv.x;
        const float chord = saturate(dot(i.normal,i.view));
        const float haze = valueNoise(float2(reach*0.11, i.world.y*0.63) + quenchFrame.cameraPos.w*0.09);
        s.albedo = float3(0,0,0);
        s.emissive = float3(1.0,0.83,0.59);
        s.opacity = (0.142 + 0.08*haze) * pow(chord,2.3) * exp(-0.026*reach) *
                    (1.0-smoothstep(78.0,142.0,reach));
        return s;
    }
    if (material > 5.5) {
        const float turn = saturate(dot(i.view,i.custom.xyz));
        const float flute = 0.56 + 0.44 * saturate(dot(i.normal,i.view));
        const float lamp = (1.27 + 2.76 * pow(turn,11.0) + 35.0 * pow(turn,205.0)) * i.custom.w;
        s.emissive = float3(1.0,0.809,0.53) * lamp * flute;
        s.roughness = 0.101;
        s.metallic = 0.41;
        return s;
    }
    if (material > 4.5) {
        const float edge = 1.0-saturate(dot(i.view,i.normal));
        const float salt = valueNoise(float2(i.world.x+i.world.z,i.world.y)*float2(35.0,3.2));
        s.opacity = 0.135 + 0.67*edge*edge + 0.08*salt;
        s.roughness = 0.067 + 0.114*salt;
        s.emissive = quenchFrame.skyAmbient.rgb*float3(0.13,0.19,0.23);
        return s;
    }
    const float3 p = i.world-i.custom.xyz;
    const float pixel = max(length(ddx(p)),length(ddy(p)));
    const float3 n = s.normal;
    const float grain = (stoneNoise(p*74.0)-0.5)*sandShows(0.052,pixel);
    const float salt = stoneNoise(p*1.52);
    const float chips = stoneNoise(p*13.8);
    const float drips = stoneNoise(p*float3(11.0,0.96,11.0));
    const float oxidised = smoothstep(0.53,0.79,0.41*chips+0.29*drips+0.3*salt+0.21*grain);
    if (material > 3.5) {
        const float copper = step(s.albedo.r*1.26,s.albedo.g);
        const float3 stain = lerp(float3(0.174,0.064,0.024),float3(0.147,0.259,0.191),copper);
        s.albedo = lerp(s.albedo,stain,0.82*oxidised) * (0.68+0.51*salt+0.32*grain);
        s.roughness = 0.31+0.41*oxidised+0.12*drips;
        s.metallic = 0.57-0.42*oxidised;
        return relief(s,i.world,0.0025*chips+0.0013*grain);
    }
    const float az = atan2(p.z,p.x);
    const float rivet = abs(frac(az*(12.0/6.2831853)+0.5)-0.5);
    const float rust = exp(-rivet*(15.0+30.0*chips)) * exp(-abs(17.2-p.y)*0.52);
    const float runoff = (0.1+0.9*drips) * (0.19 + 0.81*exp(-abs(17.5-p.y)*0.45));
    const float foot = 1.0-smoothstep(0.4,1.67,p.y+salt*0.63);
    const float flake = smoothstep(0.66,0.8,0.44*chips+0.33*salt+0.23*drips+0.22*grain);
    const float mortar = 1.0-smoothstep(0.0,0.044,abs(frac(p.y*3.67+0.034*chips)-0.5));
    const float seam = mortar * sandShows(0.23,pixel) * (0.073+0.58*foot+0.38*flake);
    s.albedo = lerp(s.albedo,float3(0.34,0.29,0.211),flake);
    s.albedo *= (0.74+0.36*salt+0.21*chips+0.31*grain-0.39*seam) *
                (1.0-0.49*foot-0.37*runoff);
    s.albedo = lerp(s.albedo,float3(0.186,0.075,0.031),rust*(0.38+0.46*drips));
    s.roughness = 0.71+0.17*chips;
    s.occlusion = 1.0-0.52*exp(-abs(p.y-17.39)*2.46)-0.24*foot;
    return relief(s,i.world,0.0032*grain+0.0039*chips-0.007*flake-0.014*seam);
}

float2 sprayBead(float2 p, float coverage, float pixel) {
    const float2 cell = floor(p);
    const float seed = hash12(cell+11.7);
    float2 d = frac(p)-0.5-0.54*(float2(hash12(cell),hash12(cell+8.37))-0.5);
    d.y *= 0.78+0.38*hash12(cell+51.31);
    const float r = 0.064+0.111*seed;
    const float q = length(d)/r;
    const float show = (1.0-smoothstep(0.52,1.9,pixel/r))*smoothstep(0.0,0.12,coverage-hash12(cell+27.1));
    return show*float2(r*max(0.0,1.0-q*q),1.0-smoothstep(0.64,1.12,q));
}

QuenchSurface marineFinish(QuenchSurface s, QuenchSurfaceInput i, bool teak, float height) {
    const float2 p = i.uv;
    const float pixel = max(length(ddx(p)),length(ddy(p)));
    const float wet = saturate(i.color.a);
    s.opacity = 1.0;
    const float stain = valueNoise(p*float2(6.7,3.8));
    const float water = saturate(wet*(0.78+0.41*stain)+0.29*(1.0-smoothstep(0.15,0.8,height)));
    float bump = 0;
    if (teak) {
        const float u = p.x + 0.0027*valueNoise(p*float2(18,3));
        const float fibres = valueNoise(float2(u*287,p.y*5.7))-0.5;
        const float fine = (valueNoise(float2(u*642,p.y*12.7))-0.5)*sandShows(0.004,pixel);
        const float grain = fibres*sandShows(0.011,pixel)+fine;
        s.albedo *= (1.09+0.24*grain+0.14*stain)*(1.0-0.29*water);
        s.roughness = lerp(0.48,0.216,water)+0.073*grain;
        bump = 0.00029*grain;
    } else {
        const float scuff = smoothstep(0.71,0.89,valueNoise(p*float2(10.3,369.0)+stain))*sandShows(0.009,pixel);
        s.albedo *= (1.0+0.085*scuff-0.064*water);
        s.roughness = lerp(0.21,0.116,water)+0.094*scuff+0.046*(stain-0.5);
    }
    const float2 drops = sprayBead(p*25.0,water*0.68,pixel*25.0)
                       + 0.51*sprayBead(p*57.0+27.1,water*0.51,pixel*57.0);
    s.roughness = lerp(s.roughness,0.053,saturate(drops.y));
    return relief(s,i.world,bump+0.017*drops.x);
}

QuenchSurface cruiserGlass(QuenchSurface s, QuenchSurfaceInput i, bool offshore) {
    const float grazing = 1.0-saturate(abs(dot(i.view,s.normal)));
    const float fresnel = 0.043+0.957*pow(grazing,5.0);
    if (!offshore) s.opacity = lerp(s.opacity,0.985,saturate(fresnel+0.23*grazing*grazing));
    return s;
}

// The four nearby normals send sunlight along slightly different paths.
// At distance t from the water measure the bundle's cross-section normal to
// its mean direction. Where it narrows more light reaches the hull.
float3 waveRay(float2 uv, float3 L) {
    const float2 slope = quenchTexture3.SampleLevel(quenchSampler3,uv,0.0).xy;
    return reflect(-L,normalize(float3(-slope.x,1.0,-slope.y)));
}

#if !QUENCH_SURFACE_HIT
// Approximate the patch of luminous water just beyond each submerged lamp.
// Use the same light list, range fade and pose as the sea itself.
float3 lampWash(QuenchSurfaceInput i, float2 outward, float level) {
    float3 sum = 0.0;
    const uint3 tile = quenchLightTile(i.pixel);
    for (int k = 0; k < int(quenchLights.count.x); ++k) {
        if (!quenchLightInTile(tile,k)) continue;
        const LocalLight lamp = quenchLights.lights[k];
        if (int(lamp.color.w)!=2 || lamp.positionRange.y>=level) continue;
        const float2 d = lamp.positionRange.xz - i.world.xz;
        const float r = lamp.positionRange.w;
        const float fade = saturate(1.0-dot(d,d)/max(r*r,0.01));
        const float2 patchDelta = d + lamp.direction.xz*1.65;
        const float face = saturate(dot(outward,patchDelta)*0.72);
        sum += lamp.color.rgb*(fade*fade*face/(4.0+dot(patchDelta,patchDelta)));
    }
    return sum;
}
#endif

float3 seaReturn(QuenchSurfaceInput i, float3 n, float pixel, bool fleet) {
    const float4 map = quenchMaterial.params[3];
    const float h = i.world.y - map.w;
    float3 L = quenchFrame.sunDir.xyz;
    const float exposure = saturate(0.82-n.y)*smoothstep(-0.19,0.12,h);
    const float3 water = sqrt(max(i.custom.rgb,0.0));
    float3 sun = quenchFrame.sunColor.rgb * (quenchFrame.sunDir.w/QUENCH_PI);
    const float wash = exposure*(1.0-smoothstep(0.0,2.4,h));
    float3 light = water*wash*(0.72*quenchFrame.skyAmbient.rgb+0.26*sun*saturate(L.y));
#if !QUENCH_SURFACE_HIT
    const float range = distance(i.world,quenchFrame.cameraPos.xyz);
    const bool lamps = fleet && i.custom.w>0.5;
    const float focus = (lamps ? 1.0 : smoothstep(0.13,0.34,L.y))*exposure*(1.0-smoothstep(1.05,4.35,h))
                      * sandShows(0.17,pixel)*(1.0-smoothstep(48.0,81.0,range));
    [branch] if (map.x>0.0 && focus>0.001 && (!fleet || i.custom.w>=0.0) && dot(water,water)>0.0) {
        // Prefer facets returning light towards the side at grazing incidence.
        // A flat mirror alone shears the pattern into long parallel streaks.
        const float2 outward = n.xz*rsqrt(max(dot(n.xz,n.xz),0.01));
        [branch] if (lamps) {
            sun = lampWash(i,outward,map.w)*0.016;
            if (dot(sun,sun)<0.000001) return light;
            L = normalize(float3(outward.x,0.83,outward.y));
            light += sun*0.12*wash;
        }
        const float grazing = 1.0-smoothstep(0.24,0.82,dot(outward,L.xz));
        const float2 horizontal = lerp(L.xz,0.68*outward,0.77*grazing);
        const float3 chief = normalize(float3(horizontal.x,L.y+0.19*grazing,horizontal.y));
        const float t = max(0.0,h)/chief.y;
        const float2 flat = i.world.xz + chief.xz*t;
        // One bounded correction for the slope of the reflecting facet. Limit
        // the search radius so nearly horizontal rays cannot jump across waves.
        const float2 first = i.world.xz + L.xz*(max(0.0,h)/max(0.13,L.y));
        const float3 reflected = waveRay(first*map.x + map.z,L);
        const float2 bend = reflected.xz+L.xz+(reflected.y-L.y)*chief.xz/chief.y;
        const float2 hit = flat - bend*(min(0.67,t*0.36)*rsqrt(1.0+5.0*dot(bend,bend)));
        const float2 uv = hit*map.x + map.z;
        const float stepSize = max(map.y,0.104+0.032*t);
        const float2 d = float2(stepSize*map.x,0.0);
        const float3 a = waveRay(uv-d,L), b = waveRay(uv+d,L);
        const float3 c = waveRay(uv-d.yx,L), e = waveRay(uv+d.yx,L);
        const float3 ray = (a+b+c+e)*0.25;
        const float3 dx = float3(1,0,0)+(b-a)*(0.5*t/stepSize);
        const float3 dz = float3(0,0,1)+(e-c)*(0.5*t/stepSize);
        const float spread = abs(dot(cross(dz,dx),ray))/max(0.13,L.y);
        const float blur = 0.168+pixel*3.1+0.011*t;
        const float gain = max(0.0,rsqrt(spread*spread+blur*blur)-1.0);
        const float facing = saturate(-dot(ray,n))*smoothstep(0.0,0.21,ray.y);
        if (!lamps && quenchFrame.cloudShadow.w>0.0)
            sun *= quenchCloudShadow(quenchCloudShadowMap,quenchCloudShadowSampler,float3(hit.x,map.w,hit.y));
        const float fresnel = 0.028+0.94*pow(1.0-saturate(L.y),5.0);
        light += sun*focus*facing*gain*(0.19+fresnel)*lerp(1.0,water,0.14);
    }
#endif
    return light;
}

// The sign painter's strokes are distances in the tangent plane of the stern quarter.
float pilotStroke(float2 p, float2 a, float2 b) {
    float2 v=b-a;
    return length(p-a-v*saturate(dot(p-a,v)/dot(v,v)));
}

float pilotLoop(float2 p) {
    float2 q=abs(p)-float2(0.018,0.008);
    return abs(length(max(q,0.0))-0.04);
}

float pilotMark(float2 p, int serial, float pixel) {
    // L3 86xP A2. Keep the two word spaces blank and mirror the baseline
    // on the other side, so both registrations read from left to right.
    float x=p.x+0.791;
    int group=x<0.338?0:x<1.173?1:2;
    float run=x-(group==0?0.0:group==1?0.448:1.266);
    int index=clamp(int(floor((run+0.018)/0.174)),0,group==1?3:1);
    float2 q=float2(run-index*0.174-0.058,p.y);
    int c=group==0?index:group==1?2+index:6+index;
    float d=1;
    float top=pilotLoop(q-float2(0,0.048));
    float bottom=pilotLoop(q+float2(0,0.048));
    if(c==0) d=min(pilotStroke(q,float2(-0.05,0.096),float2(-0.05,-0.096)),
                   pilotStroke(q,float2(-0.05,-0.096),float2(0.055,-0.096)));
    else if(c==1) d=max(min(top,bottom),min(-q.x-0.01,0.034-abs(abs(q.y)-0.048)));
    else if(c==2 || (c==4 && serial==8)) d=min(top,bottom);
    else if(c==3 || (c==4 && serial==9)) {
        float2 r=c==3?q:-q;
        d=min(pilotLoop(r+float2(0,0.048)),max(pilotLoop(r-float2(0,0.048)),min(r.x,0.073-r.y)));
        d=min(d,pilotStroke(r,float2(-0.058,-0.034),float2(-0.058,0.048)));
    } else if(c==4) d=min(pilotStroke(q,float2(-0.059,0.096),float2(0.058,0.096)),
                          pilotStroke(q,float2(0.058,0.096),float2(-0.033,-0.096)));
    else if(c==5) d=min(top,pilotStroke(q,float2(-0.058,0.048),float2(-0.058,-0.096)));
    else if(c==6) d=min(pilotStroke(float2(abs(q.x),q.y),float2(0,0.096),float2(0.062,-0.096)),
                        pilotStroke(q,float2(-0.043,-0.033),float2(0.043,-0.033)));
    else {
        d=max(top,0.029-q.y);
        d=min(d,pilotStroke(q,float2(0.054,0.029),float2(-0.058,-0.096)));
        d=min(d,pilotStroke(q,float2(-0.058,-0.096),float2(0.058,-0.096)));
    }
    float w=max(0.001,0.52*pixel);
    return (1.0-smoothstep(0.016-w,0.016+w,d))*sandShows(0.143,pixel);
}

QuenchSurface pilotPaint(QuenchSurface s, float2 uv, float pixel, int serial) {
    float2 p=float2(abs(uv.x)-8.0,uv.y);
    float2 q=uv+float2(17*serial,0);
    float chalk=valueNoise(q*float2(1.7,3.8));
    float speck=valueNoise(q*39.0);
    float wear=valueNoise(float2(q.x*4.8, q.y*98.0+1.6*chalk+1.36*sin(3.2*q.x)));
    float fine=sandShows(0.056,pixel);
    // Sixteen centimetres high, on the two quarters just above the drains.
    const float scale=0.68;
    float2 mark=float2(-(p.x-3.567)*sign(uv.x),p.y-0.791)/scale;
    [branch] if(abs(mark.x)<0.89 && abs(mark.y)<0.16)
        s.albedo=lerp(s.albedo,float3(0.88,0.815,0.66),pilotMark(mark,serial,pixel/scale)*(0.79+0.21*speck));
    s.albedo *= 0.83+0.22*chalk+0.095*speck;
    float chalking=smoothstep(0.27,0.92,0.7*chalk+0.3*speck);
    s.albedo=lerp(s.albedo,float3(0.48,0.186,0.113),0.18*chalking);
    float scratches=smoothstep(0.78,0.96,wear+0.17*(speck-0.5))*fine;
    float chafe=smoothstep(0.52,0.86,valueNoise(q*float2(1.8,5.3)));
    s.albedo=lerp(s.albedo,float3(0.71,0.575,0.396),scratches*(0.035+0.36*chafe+0.11*smoothstep(2.1,4.0,p.x)));
    // Runoff starts at the lower lips of the three ports and stern outlets,
    // with shorter stains below the rail feet. Port positions follow hull().
    float z=p.x+0.016*(speck-0.5)+0.028*(chalk-0.5);
    float port=z+1.31-0.7347*clamp(round((z+1.31)/0.7347),0.0,2.0);
    float drain=z-2.95-0.1767*clamp(round((z-2.95)/0.1767),0.0,2.0);
    float foot=min(abs(z+2.11),abs(z-2.59));
    float rust=exp(-abs(port)*24.0-abs(p.y-0.492)*7.0)*step(p.y,0.513)
              +exp(-abs(drain)*38.0-abs(p.y-0.406)*7.0)*step(p.y,0.45)
              +exp(-foot*19.0-abs(p.y-(z<0?1.19:1.02))*6.5);
    s.albedo=lerp(s.albedo,float3(0.135,0.046,0.011),saturate(rust*(0.65+0.64*speck)));
    float scum=1.0-smoothstep(0.08,0.25,p.y+0.07*(speck-0.5)+0.12*(chalk-0.5));
    s.albedo=lerp(s.albedo,float3(0.064,0.059,0.032),scum*0.68);
    s.roughness+=0.148+0.158*chalking+0.08*scratches+0.08*rust;
    return s;
}

QuenchSurface seaBed(QuenchSurface s, QuenchSurfaceInput i, float depth, float w, float grass) {
    const float2 xz = i.world.xz;
    const float shelf = 1.0;
    const float warp = valueNoise(xz*0.19)-0.5;
    const float2 q = xz+float2(2.2,-1.7)*warp;
    const float head = valueNoise(q*0.68);
    const float lace = valueNoise(q*0.27)+0.33*(head-0.5);
    const float hard = 1.0-i.color.a;
    const float reef = smoothstep(0.055,0.54,hard*(0.62+0.78*lace)+0.24*(head-0.5))*smoothstep(0.01,0.11,hard);
    const float3 sandBed = float3(0.65,0.57,0.42)*(0.82+0.29*lace+0.09*head);
    const float3 polyps = lerp(float3(0.048,0.073,0.046),float3(0.29,0.164,0.089),smoothstep(0.38,0.88,head));
    const float flat = smoothstep(0.93,0.996,i.normal.y);
    const float band = smoothstep(0.41,1.22,depth)*(1.0-smoothstep(4.4,8.0,depth));
    const float meadow = lerp(grass,smoothstep(0.49,0.71,valueNoise(q*0.05+11.7)+0.3*warp),shelf);
    const float clump = meadow*(0.75+0.45*lace)+0.39*(head-0.5);
    const float growth = flat*band*(1.0-smoothstep(0.01,0.18,hard))*smoothstep(0.12,0.83,clump);
    const float blade = (valueNoise(q*float2(12.0,4.0)+head)-0.5)*sandShows(0.24,w);
    const float3 leaf = lerp(float3(0.021,0.056,0.039),float3(0.12,0.151,0.054),lace)*(1.0+0.8*blade);
    const float3 floorTint = lerp(lerp(s.albedo,sandBed,shelf),polyps,reef);
    s.albedo = lerp(s.albedo,lerp(floorTint,leaf,0.94*growth),smoothstep(0.2,0.56,depth));
    s.occlusion *= 1.0-0.28*reef-0.22*growth;
    return s;
}

QuenchSurface coralHead(QuenchSurface s, float3 p) {
    const float w = max(length(ddx(p)),length(ddy(p)));
    const float folds = stoneNoise(p*float3(7.7,3.8,7.7));
    const float maze = 1.0-smoothstep(0.025,0.155,abs(folds-0.52));
    const float pores = (stoneNoise(p*52.0)-0.5)*sandShows(0.059,w);
    const float groove = maze*sandShows(0.25,w);
    s.albedo *= 0.84+0.39*folds-0.38*groove+0.42*pores;
    s.occlusion *= 0.71+0.29*saturate(s.normal.y);
    return relief(s,p,0.017*folds-0.006*groove+0.002*pores);
}


// Read the same patch of the scan for colour, crevices, gloss and slope.
// The scan is OpenGL (+V up), but row zero in the cooked image is at the top.
struct RockSample {
    float3 colour;
    float2 aoRough;
    float2 slope;
};

RockSample rockPlane(float2 uv) {
    RockSample r;
    r.colour = quenchTexture0.Sample(quenchSampler0,uv).rgb;
    r.aoRough = quenchTexture1.Sample(quenchSampler1,uv).rg;
    float3 normal = quenchTexture2.Sample(quenchSampler2,uv).rgb * 2.0 - 1.0;
    float2 grit = quenchTexture2.Sample(quenchSampler2,uv*5.31+0.38).rg * 2.0 - 1.0;
    r.slope = (normal.xy / max(normal.z,0.55) + 0.32*grit) * float2(1,-1);
    return r;
}

QuenchSurface tidalRock(QuenchSurface s, QuenchSurfaceInput i) {
    const float3 n = i.normal;
    // Keep smooth transitions across bevels but reject a projection seen
    // edge-on by the actual triangle, even when its vertex normals point up.
    float3 face = abs(cross(ddx(i.world),ddy(i.world)));
    face *= rsqrt(max(dot(face,face),1e-24));
    float3 weight = pow(abs(n),4.0) * smoothstep(0.06,0.41,face) + 0.025*face*face;
    weight /= max(dot(weight,float3(1,1,1)),1e-6);
    // The Blender export stores exposure, scan offset and mineral tint in RGB.
    // Unpainted pebbles default to white and just use the world projection.
    float patch = i.color.g - 1.0;
    float3 p = i.world * 0.5 + patch*float3(2.61,1.37,3.8);
    float weather = stoneNoise(i.world*0.68);
    p += (weather-0.5)*float3(0.16,0.09,-0.13);
    RockSample x = rockPlane(p.zy);
    RockSample y = rockPlane(p.xz+float2(0.73,0.21));
    RockSample z = rockPlane(p.xy+float2(0.34,0.62));
    float3 rock = weight.x*x.colour + weight.y*y.colour + weight.z*z.colour;
    float2 arm = weight.x*x.aoRough + weight.y*y.aoRough + weight.z*z.aoRough;
    float3 bump = weight.x*float3(0,x.slope.yx) + weight.y*float3(y.slope.x,0,y.slope.y)
                + weight.z*float3(z.slope,0);
    // A whole cliff in one scan would show its repeats. There a second look at it, many times as large, takes turns.
    [branch] if (quenchMaterial.params[1].y > 0.5) {
        const float3 q = i.world*0.071 + 0.41;
        const RockSample bx = rockPlane(q.zy), by = rockPlane(q.xz), bz = rockPlane(q.xy);
        const float turn = 0.45 + 0.50*smoothstep(0.30,0.70,stoneNoise(i.world*0.23+7.0));
        rock = lerp(rock, weight.x*bx.colour + weight.y*by.colour + weight.z*bz.colour, turn);
        arm = lerp(arm, weight.x*bx.aoRough + weight.y*by.aoRough + weight.z*bz.aoRough, turn);
        bump = lerp(bump, 1.4*(weight.x*float3(0,bx.slope.yx) + weight.y*float3(by.slope.x,0,by.slope.y)
                               + weight.z*float3(bz.slope,0)), 0.75*turn);
    }
    s.normal = normalize(n + 1.12*(bump-n*dot(n,bump)));

    // Bleached ledges above the spray line, olive staining in damp hollows.
    float luma = dot(rock,float3(0.25,0.65,0.10));
    float fleck = stoneNoise(i.world*8.6);
    float tide = i.world.y + 0.48*(weather-0.5) + 0.23*(fleck-0.5) + 0.28*(arm.x-1.0);
    float wet = 1.0-smoothstep(0.05,0.68,tide);
    float chalk = smoothstep(0.38,0.82,weather+0.25*n.y+0.18*(fleck-0.5));
    float algae = wet*smoothstep(0.35,0.8,fleck+0.5*(1.0-arm.x));
    float3 mineral = lerp(float3(0.65,0.68,0.69),float3(1.19,1.08,0.92),i.color.b);
    float3 stone = lerp(rock,luma*mineral,0.80);
    // Vertex exposure describes metre-scale overhangs. The scan covers smaller pores.
    float exposure = saturate(i.color.r);
    s.albedo = stone * (1.23+0.79*chalk) * lerp(float3(1,1,1),float3(0.54,0.61,0.42),algae)
             * (1.0-0.47*wet) * lerp(0.43,1.0,exposure);
    s.occlusion = lerp(0.28,1.0,arm.x) * lerp(0.18,1.0,exposure);
    s.roughness = lerp(0.35+0.59*arm.y,0.13+0.27*arm.y,wet);
    return s;
}

QuenchSurface sand(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    if (quenchMaterial.params[1].x < -6.5) {
        // A laminated pane picks up more of the horizon at grazing angles.
        // Leave the interior light to the fittings behind the glass.
        const float cosine = saturate(abs(dot(i.view,s.normal)));
        const float grazing = pow(1.0-cosine,4.0);
        const float2 edge = min(i.uv,1.0-i.uv);
        const float seal = 1.0-smoothstep(0.0,0.023,min(edge.x,edge.y));
        s.opacity = lerp(s.opacity,0.96,saturate(grazing+0.38*seal));
        s.albedo *= 1.0-0.75*seal;
        const float3 ray = reflect(-i.view,s.normal);
        const float sky = smoothstep(-0.06,0.095,ray.y);
        const float2 hit = i.world.xz+ray.xz*max(0.0,i.world.y)/max(0.09,-ray.y);
        const float ripple = valueNoise(hit*float2(0.63,1.18)+quenchFrame.cameraPos.w*0.38);
        const float3 sea = sqrt(max(i.custom.rgb,0.0))*(0.12+0.39*ripple);
        const float3 horizon = lerp(sea,float3(0.12,0.16,0.22),sky);
        s.emissive = horizon*quenchFrame.skyAmbient.rgb*(1.0-0.65*seal);
        s.emissive += i.custom.w*float3(0.095,0.043,0.016)*(1.0-grazing);
        [branch] if (abs(ray.y)<0.32 && distance(i.world,quenchFrame.cameraPos.xyz)<75.0 && quenchHasTexture(3))
            return cruiserGlass(s,i,true);
        return s;
    }
    if (quenchMaterial.params[1].x < -5.5) {
        const int serial = int(round(32.0*frac(i.custom.w)));
        i.custom.w = floor(i.custom.w);
        const float finish = floor(i.color.a*8.0);
        const float night = saturate(i.custom.w);
        s.opacity = 1.0;
        if (finish < 0.5) {
            // Fairing and fine orange peel affect the highlights on clean gelcoat.
            const float pixel = max(length(ddx(i.world)),length(ddy(i.world)));
            const float fairing = valueNoise(i.uv*float2(0.98,2.8))-0.5;
            const float peel = (valueNoise(i.uv*51.0)-0.5)*sandShows(0.038,pixel);
            const float waterOn = saturate(dot(i.custom.rgb,float3(1,1,1)));
            const float wet = (1.0-smoothstep(0.07,0.64,i.world.y+0.13*fairing))*waterOn;
            s.roughness = 0.212 + 0.048*fairing + 0.034*peel - 0.083*wet;
            s = relief(s,i.world,0.0026*fairing+0.00017*peel);
            const float3 ray = reflect(-i.view,s.normal);
            const float sheen = (1.0-smoothstep(-0.31,0.06,ray.y))*(0.19+0.43*wet);
            s.albedo *= lerp(1.0,0.54+0.46*sqrt(max(i.custom.rgb,0.0)),sheen*waterOn);
            if (i.color.a>0.031 && i.color.a<0.052) {
                const float grain = (valueNoise(i.uv*94.0)-0.5)*sandShows(0.022,pixel);
                const float vein = valueNoise(i.uv*float2(6.7,2.4)+fairing);
                s.albedo *= 0.88+0.13*vein+0.21*grain;
                s.roughness = 0.26+0.12*grain;
            } else if (i.color.a>0.08) {
                // Warm spill from the continuous light along the salon ceiling.
                const float dy = max(0.0,4.05-i.uv.y);
                const float dz = max(0.0,11.0-i.uv.x);
                s.emissive += night*float3(1,0.59,0.28)*s.albedo*(0.62/(1.0+2.7*dy*dy+dz*dz));
            } else if (i.color.a<0.03) {
                [branch] if (i.color.a>0.008) s=pilotPaint(s,i.uv,pixel,serial);
                s.emissive += s.albedo*seaReturn(i,s.normal,pixel,true);
            } else {
                // Dirt runs down the painted wheelhouse from the roof and window tracks.
                [branch] if(serial>0){
                    float seam=min(abs(i.uv.y-1.6),abs(i.uv.y-2.89));
                    float streak=valueNoise(i.uv*float2(28.0,1.7)+fairing);
                    float stain=smoothstep(0.43,0.89,streak+peel*0.17)*(0.29+0.71*exp(-seam*4.0));
                    s.albedo*=float3(0.918,0.896,0.85)+0.093*fairing-stain*float3(0.18,0.28,0.36);
                    s.roughness+=0.18+0.16*stain;
                }
                s.emissive += i.custom.rgb*quenchFrame.skyAmbient.rgb*(1.0-smoothstep(0.0,1.05,i.world.y))*0.25;
            }
        } else if (finish < 1.5) {
            s.metallic = 0.86;
            const float3 ray = reflect(-i.view,s.normal);
            const float water = (1.0-smoothstep(-0.21,0.05,ray.y));
            s.roughness = 0.155+0.072*valueNoise(i.uv*float2(1.6,81.0));
            s.albedo *= lerp(1.0,0.47+0.53*sqrt(max(i.custom.rgb,0.0)),water);
        } else if (finish < 3.5) {
            s.roughness = 0.078;
            s.metallic = 0.37;
            const float2 edge = min(i.uv,1.0-i.uv);
            const float reveal = smoothstep(0.0,0.085,min(edge.x,edge.y));
            const float3 ray = reflect(-i.view,s.normal);
            const float sky = smoothstep(-0.18,0.32,ray.y);
            const float curtain = smoothstep(0.045,0.22,edge.x);
            const float behind = valueNoise(i.uv*float2(6.0,1.4)+ray.xz*0.62);
            const float seat = smoothstep(0.14,0.31,i.uv.y+0.12*behind);
            s.albedo *= (0.32+0.51*behind+1.93*sky)*lerp(0.43,1.0,reveal);
            s.emissive = 0.18*sky*quenchFrame.skyAmbient.rgb;
            if (finish>2.5) {
                const float interior = reveal*(0.17+0.83*curtain)*(0.18+0.82*seat)*(0.12+0.92*behind);
                s.emissive += night*float3(1,0.53,0.217)*interior;
            }
        } else if (finish < 4.5) {
            s.roughness = 0.81;
            if (i.color.a<=0.58) {
                // Cotton catches a muted highlight along the grazing edge.
                const float rim = 1.0-saturate(abs(dot(i.view,s.normal)));
                const float pixel = max(length(ddx(i.world)),length(ddy(i.world)));
                const float weave = (valueNoise(i.uv*255.0)-0.5)*sandShows(0.012,pixel);
                s.albedo *= 1.0+0.12*weave;
                s.emissive += sqrt(s.albedo)*quenchFrame.skyAmbient.rgb*(0.39*rim*rim*rim);
            } else {
                // Local UVs are (longitudinal, transverse) in metres.
                const float2 p = float2(abs(i.uv.y),i.uv.x-13.14);
                const float2 d = float2(p.x-1.502,p.y-1.91*clamp(round(p.y/1.91),-1.0,1.0));
                const float cove = saturate(1.0-(3.1-p.x)*1.8);
                s.occlusion *= 0.69;
                s.emissive += night*float3(1,0.62,0.34)*(0.23*cove*cove+0.24/(1.0+36.0*dot(d,d)));
            }
        } else if (finish < 5.5) {
            s.albedo *= lerp(0.26,1.0,night);
            s.roughness = 0.14;
            s.emissive = night*i.color.rgb*10.0;
        }
        else if (finish < 6.5) {
            if (i.color.a>0.795 && i.color.a<0.809) {
                // Reeded oak. Fade individual flutes before they alias.
                const float2 uv=i.uv;
                const float width=max(length(ddx(uv)),length(ddy(uv)));
                const float flute = (0.5-0.5*cos(uv.x*142.8))*sandShows(0.047,width);
                const float grain = valueNoise(uv*float2(116.0,2.1))-0.5;
                s.albedo *= (0.78+0.31*flute+0.19*grain)*smoothstep(5.58,5.8,uv.y);
                s.roughness = 0.39+0.08*grain;
                s=relief(s,i.world,0.0026*flute+0.00031*grain);
                s.emissive += night*s.albedo*float3(1,0.52,0.18)*1.8*exp(-4.2*max(0.0,6.57-uv.y));
                return s;
            }
            const bool joinery = i.color.a>0.85;
            const float2 st = joinery ? i.uv.yx : i.uv;
            const float plank = st.y*(joinery ? 3.1 : 8.0)+0.5;
            const float px = max(length(ddx(st)),length(ddy(st)));
            const float board = hash12(float2(floor(plank),1.3));
            const float fibre = (valueNoise(st*float2(1.2,168.0)+board*11.0)-0.5)*sandShows(0.024,px);
            const float seam = (1.0-smoothstep(0.004,0.034+px*3.8,abs(frac(plank)-0.5)))*sandShows(0.11,px);
            s.albedo *= (0.86+0.14*board+0.23*fibre)*(1.0-(joinery ? 0.065 : 0.58)*seam);
            s.roughness = (joinery ? 0.32 : 0.47)+0.084*board+0.073*fibre;
            s = relief(s,i.world,0.00032*fibre-(joinery ? 0.0001 : 0.0011)*seam);
            if (i.color.a<0.8 && night>0.0) {
                // Small rail lights have a short throw along the deck. Keep the
                // pools in deck coordinates as the boat pitches and rolls.
                const float x = abs(st.y);
                const float dz = st.x-10.36;
                const float2 side = float2(x-3.297,dz-1.485*clamp(round(dz/1.485),0.0,2.0));
                const float2 end = float2(x-0.917,st.x-15.91);
                const float spill = 1.0/(1.0+23.0*dot(side,side)) + 0.7/(1.0+12.0*dot(end,end));
                s.emissive += float3(1,0.57,0.27)*s.albedo*spill*saturate(s.normal.y);
            }
            // Light from the previous riser, in the local frame of the stairs.
            if (i.color.a>0.825 && !joinery) {
                const float along = frac((st.x-16.286)/0.247);
                const float across = abs(st.y)-1.886;
                const float2 d = float2(across,0.185*along);
                const float shade = smoothstep(0.0,0.095,0.435-abs(abs(st.y)-2.17))*smoothstep(0.0,0.29,along);
                s.occlusion *= lerp(0.44,1.0,shade);
                s.emissive += night*float3(1,0.54,0.20)*s.albedo*(0.78/(1.0+94.0*dot(d,d)))
                              *saturate(s.normal.y)*step(16.52,st.x);
            }
        } else {
            const float2 st = i.uv*4.3;
            const float t = quenchFrame.windTime.x;
            const float wave = valueNoise(st+float2(0.31,-0.43)*t);
            s.roughness = 0.09;
            s.normal = normalize(s.normal+float3(wave-0.5,0,valueNoise(st.yx*1.93+t*0.56)-0.5)*0.18);
            s.albedo *= 0.23+0.24*wave;
            s.emissive = night*float3(0.016,0.27,0.33)*(0.32+wave);
        }
        return s;
    }
    if (quenchMaterial.params[1].x == -5.0) return coralHead(s,i.world);
    if (quenchMaterial.params[1].x < -3.5) return cruiserGlass(s,i,false);
    if (quenchMaterial.params[1].x < -0.5) {
        const float3 colour = sqrt(max(i.custom.rgb,0.0));
        const float height = i.world.y - i.custom.w;
        if (quenchMaterial.params[1].x < -1.5)
            s = marineFinish(s,i,quenchMaterial.params[1].x < -2.5,height);
        if (quenchMaterial.params[1].x == -2.0) {
            const float pixel = max(length(ddx(i.world)),length(ddy(i.world)));
            s.emissive += s.albedo*seaReturn(i,s.normal,pixel,false);
            return s;
        }
        const float lower = (1.0-smoothstep(0.02,0.88,height))*saturate(0.54-0.85*s.normal.y);
        const float3 sun = quenchFrame.sunColor.rgb * (saturate(quenchFrame.sunDir.y)*quenchFrame.sunDir.w/QUENCH_PI);
        const float ripple = valueNoise(i.world.xz*1.79 + quenchFrame.cameraPos.w*0.52);
        const float3 incident = quenchFrame.skyAmbient.rgb + sun*(0.39+0.18*ripple);
        s.emissive += lower * incident * colour * (0.17+0.85*s.albedo);
        return s;
    }
    if (quenchMaterial.params[1].x > 2.5) return lightStation(s,i,quenchMaterial.params[1].x);
    if (quenchMaterial.params[1].x > 1.5) return marker(s,i);

    if (quenchMaterial.params[1].x > 0.5) return tidalRock(s,i);
    const float2 xz = i.world.xz;
    const float w = max(length(ddx(xz)), length(ddy(xz)));
    const float h = i.world.y;
    const float bit = valueNoise(xz * 47.0 + 41.0);
    float3 albedo = i.color.rgb;
    s.opacity=1.0;
    s.normal=i.normal;
    // Keep the scan's grain while bleaching the calcareous sand.
    float2 uv=xz*.28+0.046*valueNoise(xz*.37);
    float3 grain=quenchTexture0.Sample(quenchSampler0,uv).rgb;
    float2 slope=quenchTexture2.Sample(quenchSampler2,uv).rg-.5;
    float textureGain=dot(grain,float3(.29,.62,.09));
    albedo *= clamp(.43+textureGain*2.64,.52,1.62);
    s.normal=normalize(s.normal+float3(slope.x,0,-slope.y)*1.3);
    const float ripples=sandRipples(xz)*sandShows(.4,w)*(1.0-smoothstep(.03,.25,h));
    if(h<-.2) {
        s.albedo=albedo;
        return seaBed(relief(s,i.world,.014*ripples),i,-h,w,0.0);
    }
    const float tide = 0.3 + 0.24 * (valueNoise(xz * 0.17 + 3.0) - 0.5) + 0.1 * (valueNoise(xz * 0.9 + 9.0) - 0.5);
    // (The bed's colours are those of sand under water: the darkening ends in the first hand of depth.)
    const float strand = 1.0;
    const float stain = valueNoise(xz * 0.52 + 6.0) - 0.5;
    const float wash = h - tide + strand * (0.17 * stain + 0.085 * (bit - 0.5) * sandShows(0.08,w));
    const float damp = (1.0 - smoothstep(-0.06 - strand*0.08, 0.04 + strand*0.16, wash)) *
                       (1.0 - smoothstep(0.0, 0.2, -h));
    albedo *= lerp(float3(1.0, 1.0, 1.0), float3(0.58, 0.55, 0.5), damp);
    const float retreat = strand*smoothstep(-0.12,0.025,h)*(1.0-smoothstep(0.047,0.19,h+0.065*stain));
    albedo *= 1.0-0.28*retreat;
    float roughness = lerp(s.roughness, 0.5, damp);
    const float above = (h - tide - 0.02) / 0.016; // squared by hand: Direct3D's pow has no answer below 0
    const float along = exp(-above * above);
    const float wrack = along * smoothstep(0.62, 0.8, valueNoise(xz * 31.0 + 4.0)) *
                        smoothstep(0.35, 0.65, valueNoise(xz * 1.7 + 31.0)) * sandShows(0.07, w);
    albedo = lerp(albedo, float3(0.1, 0.08, 0.05), 0.35 * wrack);
    // Two broken high-water marks. Keep the larger stains when the
    // individual pieces of seaweed have become smaller than a pixel.
    const float beach = strand * smoothstep(-0.15,0.12,h) * (1.0-smoothstep(0.82,1.56,h));
    const float warp = valueNoise(xz*1.83 + stain*2.7) - 0.5;
    const float flake = (valueNoise(xz*5.7 + warp) - 0.5) * sandShows(0.48,w);
    const float grit = (valueNoise(xz*15.3 + warp) - 0.5) * sandShows(0.16,w);
    const float edgeHeight = wash + 0.12*warp + 0.068*flake;
    const float mat = smoothstep(0.28,0.71,valueNoise(xz*0.42+1.3)+0.56*warp+0.58*flake);
    const float ribbon = 1.0 - smoothstep(0.012,0.094,abs(edgeHeight-0.096));
    const float trace = 1.0 - smoothstep(0.0,0.036,abs(edgeHeight+0.038+0.1*stain));
    const float bleached = 0.37;
    // Shallow hollows and ridges in the dry carbonate sand.
    const float sandDetail = bleached * smoothstep(0.05,0.29,h) * (1.0-smoothstep(1.0,1.53,h));
    const float ridges = valueNoise(xz*float2(6.7,3.8) + float2(2.1*warp,0.65*flake)) - 0.5;
    const float hollow = smoothstep(0.13,0.5,ridges + 0.32*grit) * sandShows(0.37,w);
    const float gritShadow = smoothstep(0.77,0.91,bit) * sandShows(0.067,w);
    albedo *= 1.0 - sandDetail * (0.245*hollow+0.54*gritShadow);
    const float drift = beach * (1.0-0.83*bleached) * mat * (ribbon+0.54*trace);
    albedo *= 1.0 + beach*(1.0-0.55*bleached)*(0.21*warp+0.44*flake+0.53*grit-0.15*mat);
    albedo = lerp(albedo, float3(0.087,0.059,0.028), saturate(drift*(0.78+1.4*grit)));
    roughness = lerp(roughness,0.29,strand*damp*saturate(0.69+stain+warp*0.27)*(1.0-drift));

    // A cut edge of sod above loose loam. Match the planted dunes, then
    // resolve individual blades and holes in the mat down to pixel size.
    const float4 hay=quenchTexture1.Sample(quenchSampler1,xz*.78);
    const float4 fine=quenchTexture1.Sample(quenchSampler1,float2(.8*xz.x-.6*xz.y,.6*xz.x+.8*xz.y)*1.79);
    const float exposure=i.uv.x+.39*(valueNoise(xz*2.35)-.5);
    const float patch=valueNoise(xz*1.84);
    const float weave=hay.a-.48+.57*(fine.a-.48);
    const float roots=clamp(exposure,-.84,.41)+.42*flake+.31*grit+.61*weave+.45*(patch-.5)
                     +.22*(fine.r-.43)-.64*(1.0-smoothstep(.72,.93,i.normal.y));
    const float filterWidth=.038+.21*smoothstep(.013,.25,w);
    const float inland=smoothstep(.51,.83,h);
    const float soil=inland*smoothstep(-.24-filterWidth,-.07+filterWidth,roots);
    const float sod=inland*smoothstep(-filterWidth,filterWidth,roots);
    const float dry=saturate(.52-.29*exposure+.57*(i.uv.y-.5)+.58*hay.b+.26*fine.b);
    const float3 turf=lerp(float3(.077,.132,.029),float3(.306,.221,.079),dry);
    const float3 loam=float3(.147,.097,.046)*(.79+.54*warp+.61*grit+.58*flake+.38*textureGain);
    albedo=lerp(albedo,max(.009,loam),soil);
    s.albedo=lerp(albedo,turf*max(.18,.88+.79*weave+.41*flake+.54*(patch-.5)),sod);
    s.roughness=lerp(roughness,.91,soil);
    const float thatch=sod*(.006+.0035*hay.r+.0015*fine.r+.009*flake)+.003*soil*grit;
    return relief(s,i.world,.014*ripples+thatch+.016*drift+.007*flake+.003*grit);
}
#endif

#define QUENCH_SURFACE sand
#include "quench/SurfaceEntries.hlsli"
