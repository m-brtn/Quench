// The Water section's island (sections/WaterSection.cpp), lit by the engine's standard shading. Its colour texture
// holds what a metre of the ground looks like: sand, and under the water sand, seagrass and rock; its alpha how much
// grass grows there. This surface adds what is finer than a texel: the sand's grain and mottle, ripple marks where the
// sea reaches, the band the tide left damp with a line of wrack at its top, shells, and the grass's ragged edge.
// MaterialDesc::params[0]: xy the island's middle (xz, m), z how much longer the island is along x, w the water's
// level (m).

#define QUENCH_SURFACE_SUN_FILTER lagoonShadow
#include "quench/Surface.hlsli"

#if defined(QUENCH_STAGE_FRAGMENT)
#include "IslandShade.hlsli"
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

// Distance to the bisector between two neighbouring fracture cells.
float fissure(float2 p) {
    float2 g = floor(p);
    float d1 = 8.0, d2 = 8.0;
    [unroll] for (int j=-1; j<=1; ++j) {
        [unroll] for (int i=-1; i<=1; ++i) {
            float2 c = g + float2(i,j);
            float2 q = c + 0.12 + 0.76*float2(hash12(c),hash12(c+7.13)) - p;
            float d = dot(q,q);
            d2 = min(d2,max(d1,d));
            d1 = min(d1,d);
        }
    }
    return sqrt(d2) - sqrt(d1);
}

QuenchSurface relief(QuenchSurface s, float3 p, float height) {
    const float3 dx = ddx(p), dy = ddy(p);
    const float3 u = cross(dy, s.normal), v = cross(s.normal, dx);
    const float det = dot(dx,u);
    const float3 grad = (ddx(height)*u + ddy(height)*v) * (sign(det)/max(1e-8,abs(det)));
    s.normal = normalize(s.normal - grad * rsqrt(1.0 + dot(grad,grad)));
    return s;
}

QuenchSurface limestone(QuenchSurface s, float3 p) {
    const float w = max(length(ddx(p)),length(ddy(p)));
    const float bed = stoneNoise(p*float3(0.55,1.35,0.64));
    const float m = stoneNoise(p * 2.3 + bed) - 0.5;
    const float grain = (stoneNoise(p * 9.6) - 0.5) * sandShows(0.27,w);
    const float pores = (stoneNoise(p * 35.3) - 0.5) * sandShows(0.085,w);
    const float grit = (stoneNoise(p * 113.0) - 0.5) * sandShows(0.026,w);
    const float2 q = p.xz * float2(0.71,0.92) + p.y * float2(0.37,-1.23);
    const float seam = fissure(q + 0.33*bed + 0.26*m + 0.121*grain);
    const float width = 0.028 + 0.15*saturate(m+0.14);
    const float split = (1.0-smoothstep(0.0,width+w,seam))*smoothstep(0.25,0.62,bed+grain)*
                        sandShows(0.33,w)*width/(width+w);
    const float pit = smoothstep(0.22,0.45,-pores-0.44*grain+grit*0.52);
    const float tide = p.y + 0.32*m + 0.17*grain + 0.12*pores;
    const float wet = 1.0-smoothstep(0.03,0.49,tide);
    const float algae = (1.0-smoothstep(0.09,0.74,tide)) * smoothstep(0.24,0.61,bed+m);
    const float chalk = smoothstep(0.49,0.78,bed+0.4*grain+0.26*pores);
    s.albedo *= lerp(float3(0.52,0.52,0.54),float3(1.36,1.28,1.22),bed);
    s.albedo = lerp(s.albedo, float3(0.38,0.35,0.30),0.27*chalk);
    s.albedo *= lerp(float3(1,1,1),float3(0.21,0.29,0.15),algae);
    s.albedo *= max(0.22,0.98+0.81*m+0.88*grain+0.93*pores+0.78*grit) *
                (1.0-0.71*split)*(1.0-0.63*pit)*(1.0-0.57*wet);
    s.occlusion = 1.0-0.62*max(split,pit);
    s.roughness = lerp(0.84+0.23*grain,0.29,wet);
    return relief(s,p,0.092*m + 0.033*grain + 0.009*pores + 0.003*grit - 0.031*split - 0.006*pit);
}

// The buoy stores local x + 0.76 z and height in UV, and z in vertex alpha.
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

// A curtain set back from the glass. The reveal moves in the opposite
// direction to the observer and the room stays darker under the lintel.
QuenchSurface windowPane(QuenchSurface s, QuenchSurfaceInput i) {
    const float3 along=cross(float3(0,1,0),i.normal);
    const float facing = max(0.23,dot(i.normal,i.view));
    const float2 room=i.uv - float2(dot(i.view,along),-i.view.y)*0.117/facing;
    const float seed=frac(i.color.b*73.9);
    const float folded=sin(77.0*room.x+seed*3.0)*sandShows(0.12,length(fwidth(room)));
    const float gap=abs(room.x-0.44-0.18*seed);
    const float linen=smoothstep(0.15+0.29*seed,0.19+0.29*seed,gap+0.008*folded);
    const float blind=1.0-smoothstep(0.0,0.013,room.y-seed*seed*0.52);
    const float inside=step(0.0,min(room.x,room.y))*step(max(room.x,room.y),1.0);
    const float3 cloth=float3(0.37,0.321,0.244)*(0.81+0.17*folded);
    const float3 tint=lerp(s.albedo*0.32,cloth,max(linen,blind));
    s.albedo=lerp(float3(0.043,0.033,0.021),tint,inside);
    s.occlusion=0.36+0.56*smoothstep(0.0,0.68,room.y);
    s.roughness=0.15+0.044*valueNoise(i.world.xy*6.13+i.world.z);
    // Cool skylight reflected from the street side under the eaves.
    const float sky=0.017+0.041*smoothstep(-0.25,0.43,i.view.y)+0.029*seed;
    s.emissive+=quenchFrame.skyAmbient.rgb*sky*float3(0.74,0.98,1.0);
    // The parking lots use the same material for low, wide windscreens. Tag only residential panes.
    const float occupied = step(0.48,seed) * step(0.5,i.color.a) * inside;
    const float fill = (0.18+0.79*room.y) * (1.0-0.51*max(linen,blind)) * (0.91+0.09*folded);
    s.emissive += i.custom.x * occupied * fill * lerp(float3(1.49,0.71,0.25),float3(0.39,0.53,0.61),step(0.91,seed));
    s.opacity = 1.0;
    s.metallic=0.09;
    return s;
}

// Beyond the first few streets, filter whole bays down to a mean window coverage.
// The seed belongs to a room, so the illuminated windows stay put as the boat moves.
QuenchSurface apartment(QuenchSurface s, QuenchSurfaceInput i) {
    if(i.uv.y < -1.0) {
        s.emissive=i.custom.x*6.3*s.albedo;
        s.albedo*=0.3;
        return s;
    }
    const float style = round(4.0*i.color.a);
    const float2 footprint = max(fwidth(i.uv), 0.006);
    const float2 cell = floor(i.uv);
    const float2 uv = frac(i.uv);
    const float clear = 1.0-smoothstep(0.31, 1.12, max(footprint.x, footprint.y));
    const float wall = round(dot(i.world.xz,i.normal.xz)*3.0);
    const float seed = hash12(cell + float2(wall,style)*13.0 + i.normal.xz*35.1);
    const float bay = hash12(float2(cell.x,wall));
    const float2 halfWidth = style == 1.0 ? float2(0.45,0.386) :
        (style == 0.0 ? float2(0.215+0.16*bay,0.256) : float2(0.306+0.1*bay,0.332));
    const float2 delta = uv - float2(0.5, 0.52);
    const float2 edge = halfWidth - abs(delta);
    const float2 pane = saturate(edge / footprint + 0.5);
    const float area = 4.0 * halfWidth.x * halfWidth.y;
    const float window = lerp(area,pane.x*pane.y,clear)*step(0.0,i.uv.y)*(1.0-abs(i.normal.y));
    const float facing = max(0.28,dot(i.normal,i.view));
    const float2 along = abs(i.normal.zx);
    const float2 room = delta - float2(dot(i.view.xz,along),i.view.y)*0.064/facing;
    const float2 jamb = saturate((halfWidth-abs(room))/footprint+0.5);
    const float inside = lerp(0.85,jamb.x*jamb.y,clear);
    const float tilt = smoothstep(0.32, 0.78, seed);
    const float shade = smoothstep(0.27,0.33,room.y+0.43*seed*seed);
    const float linen = smoothstep(0.13,0.21,abs(room.x)+0.14*bay-0.31*seed);
    const float2 frame = saturate((edge-0.021)/footprint+0.5);
    const float mullion = saturate((0.014-abs(delta.x))/footprint.x+0.5);
    const float opening = window*lerp(0.88,frame.x*frame.y*(1.0-mullion),clear);
    const float3 sky = float3(0.028,0.057,0.076)*(0.7+0.6*tilt);
    const float3 reflected = lerp(sky,float3(0.34,0.297,0.224),max(linen,shade)*0.71);
    const float ledge = 1.0-0.36*clear*smoothstep(0.64,1.0,uv.y);
    const float streak = valueNoise(float2(dot(i.world.xz,along)*2.1,i.world.y*0.33));
    const float cover = islandShade(i.world);
    const float3 plaster = s.albedo * (0.82+0.25*streak)*ledge;
    s.albedo = lerp(lerp(plaster,plaster*0.59,window),reflected*(0.23+0.77*inside),opening);
    s.occlusion = lerp(0.57,0.95,smoothstep(1.46,6.1,i.world.y))*(0.46+0.54*cover);
    s.emissive += quenchFrame.skyAmbient.rgb * opening * float3(0.023,0.043,0.059)*(1.7-facing);
    s.roughness = lerp(0.83,0.24,opening);
    const float3 lamp = lerp(float3(0.73,0.35,0.123),float3(0.44,0.57,0.63),step(0.93,seed));
    s.emissive += i.custom.x * opening * lamp * lerp(0.37,step(0.61,seed)*(0.26+2.6*tilt*seed*seed),clear) * (1.0-0.62*shade);
    s.opacity = 1.0;
    return s;
}

QuenchSurface masonry(QuenchSurface s, QuenchSurfaceInput i) {
    const float3 p=i.world;
    const float3 n=abs(i.normal);
    const float2 st=n.y>0.6?p.xz:float2(n.x>n.z?p.z:p.x,p.y);
    const float w=length(fwidth(st));
    const float wash=valueNoise(st*float2(2.6,0.55))-0.5;
    const float stain=valueNoise(st*0.68)-0.5;
    const float grit=(valueNoise(st*37.0)-0.5)*sandShows(0.068,w);
    const float wet=1.0-smoothstep(0.04,0.93,p.y+wash*0.27+grit*0.23);
    s.albedo*=(0.95+0.27*stain+0.15*wash+0.33*grit)*(1.0-0.73*wet);
    s.roughness=0.77+0.16*stain-0.34*wet;
    // Road pools below the cantilevered arms on the utility poles.
    if (i.custom.x>0.0 && p.y<1.96 && p.z<120.0 && n.y>0.96) {
        const float2 uv=islandUV(p.xz);
        const float lamp=1.0-quenchTexture3.SampleLevel(quenchSampler3,uv,0.0).a;
        if(all(uv>0.0) && all(uv<1.0))
            s.emissive+=float3(1.0,0.641,0.29)*lamp*s.albedo*1.58;
    }
    float height=0.002*grit;
    // Opaque finish tags match Waterfront::Finish. A board, a slab and a
    // metal sheet can have the same normal but very different highlights.
    const int finish = int(round(8.0*i.color.a));
    s.opacity=1.0;
    if (finish == 1) {
        const float2 wood = n.y>0.6 ? p.xz : st.yx;
        const float fibre = valueNoise(wood*float2(2.1,74.0)+wash*1.1)-0.5;
        const float split = valueNoise(wood*float2(0.64,23.0)+stain)-0.5;
        const float worn = smoothstep(0.13,0.44,stain+0.29*fibre)*(1.0-wet);
        const float damp = 1.0-smoothstep(0.11,0.57,p.y+wash*0.13);
        s.albedo = lerp(s.albedo,float3(0.38,0.333,0.286),worn*0.5);
        s.albedo *= (0.95+0.39*fibre*sandShows(0.046,w)+0.36*split*sandShows(0.17,w)) *
                    lerp(float3(1,1,1),float3(0.29,0.41,0.32),damp);
        s.roughness=0.78+0.12*split-0.44*damp;
        height+=0.003*fibre+0.005*split;
    } else if (finish == 10) {
        const float chips=(valueNoise(st*float2(19.0,32.0)+wash*3.1)-0.5)*sandShows(0.09,w);
        s.albedo*=0.86+0.65*chips+0.53*grit+0.47*stain;
        s.roughness=0.94;
        height+=0.012*chips+0.009*grit;
    } else if (finish == 2) {
        const float axis=(n.x>n.z?p.z:p.x)/0.42;
        const float seam = abs(frac(axis+0.5)-0.5);
        const float rib = (1.0-smoothstep(0.019,0.081,seam))*sandShows(0.41,w);
        const float sheet = hash12(float2(floor(axis),n.x>n.z?1.0:0.0))-0.5;
        const float salt=smoothstep(0.08,0.47,stain+0.31*wash);
        const float run = n.x>n.z ? p.x : p.z;
        const float runoff = valueNoise(float2(axis*2.7+0.18*wash,run*0.48))-0.5;
        const float oxide = smoothstep(0.18,0.48,runoff+0.22*grit-0.22*sheet);
        s.albedo=lerp(s.albedo,float3(0.22,0.122,0.072),oxide*0.32);
        s.albedo*=1.02+0.17*sheet-0.23*rib+0.24*salt+0.28*runoff;
        s.metallic=0.19;
        s.roughness=0.39+0.18*salt+0.09*sheet+0.22*oxide;
        height+=0.021*rib;
    } else if (finish == 3) {
        const float u=frac(st.y*5.7);
        const float reveal=smoothstep(0.83,0.99,u)*sandShows(0.32,w);
        const float chalk=valueNoise(st*float2(4.6,0.68));
        const float streak = valueNoise(st*float2(7.5,0.46)+0.085*wash);
        const float worn = smoothstep(0.64,0.83,0.65*streak+0.35*chalk+0.18*grit);
        s.albedo=lerp(s.albedo,float3(0.239,0.151,0.091),0.44*worn);
        // The bottom of a lap catches dirt. A worn board bleaches along
        // the grain, with a damp band under the eave and at each sill.
        const float course=floor(st.y*5.7);
        const float board=hash12(float2(course,floor(st.x*0.23+frac(course*0.39))))-0.5;
        const float fibre=valueNoise(st*float2(1.7,62.0)+board*11.0+wash*0.82)-0.5;
        const float rim=min(i.uv.y,1.0-i.uv.y);
        const float run=exp(-max(0.0,rim)*7.0)*(0.18+0.47*streak);
        s.albedo*=0.92+0.26*chalk-0.42*reveal-0.34*worn-run+0.136*board+0.24*fibre*sandShows(0.082,w);
        s.roughness=0.68+0.19*worn+0.16*streak;
        height+=(0.011*(u-reveal)+0.002*fibre)*sandShows(0.32,w);
    } else if (finish == 9) {
        // Split cedar shakes. Each course laps the one below it. Narrow
        // runnels follow the fall of the roof across many short pieces.
        const float2 plane=n.x>n.z?p.zx:p.xz;
        const float row=p.y*10.4;
        const float offset=hash12(float2(floor(row),3.7));
        const float along=plane.x*4.77+offset+0.031*wash;
        const float piece=hash12(float2(floor(along),floor(row)))-0.5;
        const float grain=valueNoise(plane*float2(48.0,2.1)+wash*0.45)-0.5;
        const float runoff=valueNoise(plane*float2(4.1,0.46)+stain*0.29)-0.5;
        const float moss=smoothstep(0.11,0.51,runoff+0.52*stain+0.28*grain);
        const float split=smoothstep(0.41,0.5,abs(frac(along)-0.5));
        const float lip=smoothstep(0.72,1.0,frac(row)+0.14*piece+0.056*grain);
        const float visible=sandShows(0.28,w);
        s.albedo=lerp(s.albedo,float3(0.154,0.14,0.126),0.29+0.36*wash);
        s.albedo*=1.02+0.47*runoff-0.33*moss+visible*(0.39*piece-0.24*split-0.33*lip+0.29*grain);
        s.roughness=0.86+0.12*grain;
        height+=visible*(0.014*frac(row)-0.012*lip-0.007*split+0.005*grain);
    } else if (finish == 5) {
        s.albedo*=0.95+0.12*wash;
        s.roughness=0.93;
    } else if (finish == 6) {
        const float streak=valueNoise(st*float2(6.7,0.61));
        const float tide=p.y+0.13*wash+0.09*grit+0.14*stain;
        const float algae=1.0-smoothstep(0.07,0.59,tide-0.22*streak);
        const float salt=exp(-abs(tide-0.71)*8.0);
        const float drip=exp(-abs(p.y-2.11)*2.65)*streak;
        s.albedo=lerp(s.albedo,float3(0.038,0.046,0.021)*(0.6+streak),algae*0.92);
        s.albedo*=(1.0+0.41*salt-0.44*drip-0.13*streak);
        s.occlusion=0.97-0.42*algae-0.25*drip;
        height+=0.006*algae*streak;
    } else if (finish == 7) {
        s.roughness=0.47+0.13*stain;
    } else if (abs(i.color.a-0.5)<0.01) {
        // Clipped lawns on the paved garden lots use the same blade atlas as the dunes.
        const float2 uv = st*0.34;
        const float4 blade = quenchTexture1.SampleGrad(quenchSampler1,frac(uv),ddx(uv),ddy(uv));
        s.albedo = lerp(s.albedo,float3(0.26,0.19,0.081),saturate(0.59*blade.b+0.38*stain)) *
                   (0.25+1.23*blade.a+0.21*wash);
        s.opacity=1.0;
        height += 0.014*blade.r;
    } else if(i.color.a<0.01 && n.y>0.999){
        s.opacity=1.0;
        // Finer exposed stones glint through the binder. Keep the rut
        // direction on the through road even across a junction.
        const float aggregate = (valueNoise(st*92.0)-0.5)*sandShows(0.034,w)
                                + (valueNoise(st*16.5+wash)-0.5)*sandShows(0.21,w)*0.46;
        const float stone = 0.73*grit + 0.93*aggregate;
        const float along = 1.0-smoothstep(4.0,4.38,abs(i.uv.y));
        const float axle = abs(abs(i.uv.y)-2.11);
        const float rubber = (1.0-smoothstep(0.05,0.47,abs(axle-0.8)+0.12*wash))*along;
        const float repair = smoothstep(0.65,0.73,valueNoise(st*0.57)+0.056*grit+0.072*wash);
        const float dirt = smoothstep(0.62,0.85,valueNoise(st*2.9)+0.13*stain+0.15*grit);
        s.albedo *= (1.25+0.52*along)*(1.0+0.73*stone-0.14*rubber-0.12*repair-0.13*dirt);
        const float aa=clamp(fwidth(i.uv.y)*0.45,0.006,0.19);
        const float stripe=abs(abs(i.uv.y)-0.125);
        const float worn = saturate(0.69+stone*0.73+0.36*stain-0.24*repair);
        const float paint=(1.0-smoothstep(0.052-aa,0.052+aa,stripe+grit*0.017))*
                          smoothstep(-67.0,-64.0,p.z)*(1.0-smoothstep(0.48,1.8,fwidth(i.uv.y)));
        const float shoulder = 1.0-smoothstep(0.045-aa,0.045+aa,abs(i.uv.x+0.38)+0.012*grit);
        s.albedo=lerp(s.albedo,float3(0.64,0.426,0.132),paint*worn);
        s.albedo=lerp(s.albedo,float3(0.59,0.57,0.49),shoulder*worn*along*0.76);
        height += 0.006*stone+0.0015*paint;
        s.roughness=0.84-0.12*rubber+0.13*stone;
    } else if(n.y>0.78 && n.y<0.999 && p.y<1.8) {
        // Rough sand between the stones on the sloping bank.
        s.albedo *= (0.62+0.28*stain+0.38*grit+0.31*wash);
        height += 0.031*stain+0.015*grit;
    } else if(n.y>0.78 && n.y<0.999){
        // Clay barrel tiles with staggered overlaps and salt bleaching.
        const float2 tile=float2(n.x>n.z?p.z:p.x, p.y)*float2(4.65,8.35);
        const float row=floor(tile.y);
        const float arch=0.5+0.5*cos(6.2831853*tile.x);
        const float lip=smoothstep(0.71,0.99,frac(tile.y));
        const float visible=sandShows(0.25,w);
        const float fired=hash12(float2(floor(tile.x+0.5),row))-0.5;
        s.albedo*=0.93+visible*(0.39*fired+0.23*arch-0.39*lip);
        height+=visible*(0.026*arch-0.009*lip);
    } else if(n.y>0.999){
        const float2 slab = st*float2(0.86,1.64);
        const float2 d=abs(frac(slab)-0.5);
        const float grout=smoothstep(0.472,0.5,max(d.x,d.y))*sandShows(0.9,w);
        s.albedo*=0.94+0.12*hash12(floor(slab))-0.31*grout;
        height-=0.007*grout;
    } else {
        const float edge=min(i.uv.y,1.0-i.uv.y);
        const float runoff=valueNoise(st*float2(13.4,1.28));
        s.albedo*=1.0-0.31*exp(-edge*8.0)*runoff;
        s.occlusion=0.49+0.5*smoothstep(0.0,0.18,edge);
        if(p.y<2.1) {
            const float2 block = st*float2(0.72,2.1);
            const float2 d=abs(frac(block+float2(0.5*floor(block.y),0))-0.5);
            const float mortar=smoothstep(0.472,0.5,max(d.x,d.y))*sandShows(0.68,w);
            s.albedo*=1.0-0.23*mortar;
            height-=0.009*mortar;
        }
    }
    const float shade = islandShade(p);
    s.occlusion *= shade;
    s.albedo *= lerp(1.0,shade,0.22);
    return relief(s,p,height);
}

// The headland light. World-space deposits cross the paint courses. Water runs from
// the gallery brackets and the exposed shoulders on the window surrounds.
QuenchSurface lightStation(QuenchSurface s, QuenchSurfaceInput i, float material) {
    if (material > 8.5) {
        s.roughness=0.47;
        s.metallic=0.39;
        return s;
    }
    if (material > 7.5) {
        const float3 p=i.world-i.custom.xyz;
        const float2 st=abs(i.normal.y)>0.58 ? p.xz : float2(abs(i.normal.x)>0.5 ? p.z : p.x,p.y);
        const float pixel=length(fwidth(st));
        const float wash=valueNoise(st*float2(2.4,1.27));
        const float ridge=valueNoise(st*float2(61,3.1)+wash*0.9)-0.5;
        const float grain=ridge*sandShows(0.043,pixel);
        const float split=stoneNoise(p*float3(14,3.4,14));
        const float damp=1.0-smoothstep(0.02,1.24,p.y+wash*0.31);
        const float lower=exp(-abs(p.y-2.85)*3.1);
        const float bare=smoothstep(0.63,0.84,0.49*split+0.51*wash+0.62*grain+0.17*lower);
        const float paint=smoothstep(0.047,0.113,s.albedo.g-s.albedo.r);
        const float glass=1.0-step(0.028,s.albedo.r);
        const float cut=abs(frac(st.x/0.19)-0.5);
        const float joint=paint*(1.0-smoothstep(0.0,0.08,cut))*sandShows(0.14,pixel);
        const float nail=exp(-abs(p.y-5.67)*2.9)*joint;
        const float3 wood=lerp(s.albedo,float3(0.251,0.189,0.123),paint*bare);
        s.albedo=wood*(0.72+0.25*wash+0.23*split+0.44*grain)*(1.0-0.6*damp-0.29*lower)*(1.0-0.52*joint-0.34*nail);
        s.roughness=lerp(0.72+0.18*wash,0.18,glass);
        s.occlusion=0.95-0.42*exp(-abs(p.y-2.57)*2.1)-0.31*damp;
        s.emissive=i.custom.w*glass*float3(0.73,0.347,0.108)*(0.51+0.36*wash)*step(0.0,p.x);
        return relief(s,i.world,0.0024*grain+0.003*split-0.003*bare-0.005*joint);
    }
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

// A bead is a small convex lens in the clear coat. The coordinates are in the
// hull's frame, so neither the salt traces nor the beads slide as the hull heels.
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

// Short path for submerged terrain. Use the existing cover channels for the
// lagoon and the shelf, keeping the soft meadow out of the hard reef.
QuenchSurface seaBed(QuenchSurface s, QuenchSurfaceInput i, float depth, float w, float grass) {
    const float2 xz = i.world.xz;
    const float shelf = smoothstep(68.0,148.0,xz.y);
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
    const float meadow = lerp(grass,smoothstep(0.49,0.71,valueNoise(q*0.037+11.7)+0.3*warp),shelf);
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

// Reflected positions follow the curved glazing in world space. Keep the sky
// reflection for open water. Soften distant silhouettes with the map's mips.
QuenchSurface cruiserGlass(QuenchSurface s, QuenchSurfaceInput i) {
    const float grazing = 1.0-saturate(abs(dot(i.view,s.normal)));
    const float fresnel = 0.043+0.957*pow(grazing,5.0);
    s.opacity = lerp(s.opacity,0.985,saturate(fresnel+0.23*grazing*grazing));
    const float3 ray = reflect(-i.view,s.normal);
    float cover = 0.0;
    float3 coast = 0.0;
    float t = 3.0;
    [loop] for (int k=0; k<16; ++k) {
        const float3 p = i.world + t*ray;
        if (p.y < 0.0 || p.y > 32.0 || cover > 0.985) break;
        const float2 uv = (p.xz+float2(192,152))/float2(640,1366);
        if (all(uv>0.0) && all(uv<1.0)) {
            const float4 land = quenchTexture3.SampleLevel(quenchSampler3,uv,clamp(t*0.015-0.42,0.0,2.4));
            const float top = land.a*31.875;
            const float softness = 0.34+0.013*t;
            const float hit = smoothstep(-softness,softness,top-p.y)*saturate(top*2.0);
            const float weight = hit*(1.0-cover)*(1.0-smoothstep(95.0,215.0,t));
            coast += land.rgb*weight;
            cover += weight;
        }
        t = t*1.19+2.2;
    }
    const float3 daylight = quenchFrame.skyAmbient.rgb +
        quenchFrame.sunColor.rgb*(0.29*saturate(quenchFrame.sunDir.y)*quenchFrame.sunDir.w/QUENCH_PI);
    s.occlusion *= 1.0-0.88*cover;
    s.emissive += coast*daylight*fresnel*float3(0.81,0.94,1.0);
    return s;
}

QuenchSurface sand(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    if (quenchMaterial.params[1].x < -4.5) return coralHead(s,i.world);
    if (quenchMaterial.params[1].x < -3.5) return cruiserGlass(s,i);
    if (quenchMaterial.params[1].x < -0.5) {
        const float3 colour = sqrt(max(i.custom.rgb,0.0));
        const float height = i.world.y - i.custom.w;
        if (quenchMaterial.params[1].x < -1.5)
            s = marineFinish(s,i,quenchMaterial.params[1].x < -2.5,height);
        const float lower = (1.0-smoothstep(0.02,0.88,height))*saturate(0.54-0.85*s.normal.y);
        const float3 sun = quenchFrame.sunColor.rgb * (saturate(quenchFrame.sunDir.y)*quenchFrame.sunDir.w/QUENCH_PI);
        const float ripple = valueNoise(i.world.xz*1.79 + quenchFrame.cameraPos.w*0.52);
        const float3 incident = quenchFrame.skyAmbient.rgb + sun*(0.39+0.18*ripple);
        s.emissive += lower * incident * colour * (0.17+0.85*s.albedo);
        return s;
    }
    if (quenchMaterial.params[1].x > 2.5) return lightStation(s,i,quenchMaterial.params[1].x);
    if (quenchMaterial.params[1].x > 1.5) return marker(s,i);
    if (quenchMaterial.params[1].x > 0.5) return limestone(s, i.world);
    if (quenchMaterial.params[1].w > 0.5) {
        const float3 p = i.world;
        const float2 st = abs(s.normal.y) > 0.5 ? p.xz : float2(p.y, p.x + p.z);
        const float warp = valueNoise(st * float2(2.6, 9.0));
        const float grain = valueNoise(st * float2(4.0, 85.0) + warp * 1.8);
        const float weather = valueNoise(st * float2(1.7, 15.0));
        s.albedo *= (0.57 + 0.67 * weather + 0.52 * (grain - 0.5) * sandShows(0.03, length(fwidth(st)))) *
                    lerp(0.29, 1.0, smoothstep(0.07, 0.62, p.y + warp * 0.21));
        return s;
    }
    // Distant pools on the terraces. Two crossing ripple trains disturb the
    // normal and the focus of the light on the blue tile.
    if (quenchMaterial.params[1].z > 0.5) {
        const float t = quenchFrame.cameraPos.w;
        const float2 p = i.world.xz;
        const float a = valueNoise(p * 4.7 + float2(t, 0.3 * t)) - 0.5;
        const float b = valueNoise(p * 6.3 - float2(0.6 * t, 1.4 * t)) - 0.5;
        const float2 edge = float2(i.uv.x, (i.uv.y + 0.248 * i.uv.x * i.uv.x) / (1.0 + 0.22 * i.uv.x));
        const float shallow = smoothstep(0.68, 1.0, length(edge));
        s.normal = normalize(s.normal + float3(0.14 * a, 0.0, 0.13 * b));
        const float streaks = pow(saturate(1.0 - abs(a + b) * 4.0), 3.0);
        const float shade = smoothstep(0.23, 0.88, edge.y + a * 0.13);
        s.albedo *= (0.77 + 0.36 * shallow + 0.51 * streaks) * (1.0 - 0.52 * shade);
        s.roughness = 0.12 + 0.04 * b;
        const float glow = exp(-3.1*length(edge-float2(0.55,-0.41))) + exp(-3.1*length(edge+float2(0.57,0.37)));
        s.emissive += i.custom.x * float3(0.014,0.41,0.396) * (0.21+glow)*(0.72+0.37*streaks);
        return s;
    }
    if (quenchMaterial.params[1].y > 4.5) return apartment(s,i);
    if (quenchMaterial.params[1].y > 3.5) {
        const float3 toShade = -float3(i.uv.x, (i.color.a - 0.5) / 0.24, i.uv.y);
        const float distance2 = dot(toShade, toShade);
        const float wrap = 0.42 + 0.58 * saturate(dot(s.normal, toShade) * rsqrt(0.01 + distance2));
        s.emissive += float3(1.0,0.57,0.29) * s.albedo * (wrap * 0.7 / (0.79 + distance2));
        s.opacity = 1.0;
        return s;
    }
    if (quenchMaterial.params[1].y > 2.5) {
        const float grazing = 1.0 - saturate(dot(i.view, i.normal));
        s.opacity += 0.58 * grazing * grazing * grazing;
        s.emissive += quenchFrame.skyAmbient.rgb * float3(0.045,0.071,0.087);
        return s;
    }
    if (quenchMaterial.params[1].y > 1.5) return windowPane(s,i);
    if (quenchMaterial.params[1].y > 0.5) return masonry(s,i);
    const float grassy = s.opacity;
    s.opacity = 1.0;
    const float2 xz = i.world.xz;
    const float h = i.world.y - quenchMaterial.params[0].w;
    const float w = length(max(abs(ddx(xz)), abs(ddy(xz)))) + 1e-5;

    // Past the lit shelf the water extinguishes fine detail. Skip both
    // shoreline and colony work on the deep floor.
    [branch] if (h < -14.0) return s;

    // Sand: mottle, grain, a few shells and pebbles.
    float3 albedo = s.albedo * (1.0 + 0.1 * (valueNoise(xz * 0.37 + 3.0) - 0.5) +
                                0.12 * (valueNoise(xz * 1.9 + 11.0) - 0.5) * sandShows(1.0, w) +
                                0.16 * (valueNoise(xz * 19.0) - 0.5) * sandShows(0.11, w) +
                                0.2 * (valueNoise(xz * 71.0 + 5.0) - 0.5) * sandShows(0.03, w));
    const float bit = valueNoise(xz * 47.0 + 41.0);
    const float bits = smoothstep(0.86, 0.9, bit) * smoothstep(0.45, 0.7, valueNoise(xz * 0.9 + 17.0)) *
                       sandShows(0.045, w) * (1.0 - smoothstep(1.2, 2.0, h));
    albedo = lerp(albedo, hash12(floor(xz * 47.0 + 41.0)) > 0.45 ? float3(0.66, 0.62, 0.54) : float3(0.2, 0.17, 0.14),
                  0.6 * bits);

    // Ripple marks, from a little above the water down into the shallows; a bump for the light and, under the
    // water, where the light is even, a shade.
    const float marked = (1.0 - smoothstep(0.05, 0.3, h)) * smoothstep(0.3, 0.6, valueNoise(xz * 0.09 + 13.0)) *
                         sandShows(0.4, w);
    float3 normal = s.normal;
    [branch] if (marked > 0.0) {
        const float e = 0.03;
        const float here = sandRipples(xz);
        const float2 slope = float2(sandRipples(xz + float2(e, 0.0)) - here, sandRipples(xz + float2(0.0, e)) - here) / e;
        normal = normalize(normal - 0.02 * marked * float3(slope.x, 0.0, slope.y));
        albedo *= 1.0 + 0.16 * marked * (here - 0.5) * saturate(-h * 4.0 + 0.3);
    }

    // Below the swash, skip all dry beach, turf, street and bluff shading.
    [branch] if (h < -0.2) {
        s.albedo = albedo;
        s.normal = normal;
        return seaBed(s,i,-h,w,grassy);
    }

    // What the tide left damp: darker and smoother up to a ragged line, bits of wrack along it.
    const float tide = 0.3 + 0.24 * (valueNoise(xz * 0.17 + 3.0) - 0.5) + 0.1 * (valueNoise(xz * 0.9 + 9.0) - 0.5);
    // (The bed's colours are those of sand under water: the darkening ends in the first hand of depth.)
    const float strand = smoothstep(86.0,113.0,abs(xz.x)) * (1.0 - smoothstep(12.0,60.0,xz.y));
    const float stain = valueNoise(xz * 0.52 + 6.0) - 0.5;
    const float wash = h - tide + strand * (0.17 * stain + 0.085 * (bit - 0.5) * sandShows(0.08,w));
    const float damp = (1.0 - smoothstep(-0.06 - strand*0.08, 0.04 + strand*0.16, wash)) *
                       (1.0 - smoothstep(0.0, 0.2, -h));
    albedo *= lerp(float3(1.0, 1.0, 1.0), float3(0.58, 0.55, 0.5), damp);
    const float retreat = strand*smoothstep(-0.12,0.025,h)*(1.0-smoothstep(0.047,0.19,h+0.065*stain));
    albedo *= 1.0-0.28*retreat;
    float roughness = lerp(s.roughness, 0.5, damp);
    const float along = exp(-pow((h - tide - 0.02) / 0.016, 2.0));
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
    const float bleached = smoothstep(97.0,118.0,xz.x)*(1.0-smoothstep(-97.0,-50.0,xz.y));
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

    roughness = lerp(roughness,0.175,retreat);
    // Two rotated scales of overlapping blades, in metres. Include height
    // in the projection so fibres are not pulled down the steep dune faces.
    const float2 slopeUV = xz + h*s.normal.xz*0.19;
    const float2 shortUV = slopeUV * 0.32;
    const float2 longUV = float2(0.076*xz.x+0.109*xz.y,-0.109*xz.x+0.076*xz.y)+h*0.043;
    const float4 shortGrass = quenchTexture1.SampleGrad(quenchSampler1,frac(shortUV),ddx(shortUV),ddy(shortUV));
    const float4 longGrass = quenchTexture1.SampleGrad(quenchSampler1,frac(longUV),ddx(longUV),ddy(longUV));
    const float fibre = shortGrass.a-0.51;
    const float tuft = longGrass.a;
    const float patch = valueNoise(xz*0.39+warp*0.41)+0.31*flake;
    const float moss = valueNoise(xz*0.119+patch*0.38+stain*0.22);
    const float cluster = patch*0.33 + moss*0.47 + tuft*0.2 + 0.21*fibre;
    const float grassLine = h + 0.91*(cluster-0.5)+0.29*warp;
    const float band = smoothstep(0.81,1.81,grassLine);
    const float dune = smoothstep(102.0,111.0,xz.x)*(1.0-smoothstep(-87.0,-78.0,xz.y));
    const float root = valueNoise(xz/4.7)+0.48*(valueNoise(xz*0.86)-0.5);
    const float sparse = 1.0-smoothstep(0.86,2.31,h+0.63*(root-0.5)+0.52*fibre);
    const float grown = (1.0-0.86*dune*sparse)*smoothstep(0.19,0.78,0.36*grassy+0.64*band+0.94*(cluster-0.49)+0.33*flake+0.26*grit)
                        * smoothstep(0.61,1.16,h);
    const float dry = smoothstep(0.44,0.94,1.0-moss+0.53*(patch-0.5)+0.47*shortGrass.b);
    const float3 leaf = lerp(float3(0.043,0.082,0.026),float3(0.126,0.176,0.049),cluster);
    const float3 hay = lerp(float3(0.133,0.104,0.046),float3(0.33,0.251,0.114),shortGrass.b);
    const float3 grass = lerp(leaf,hay,dry*0.82);
    const float gap = smoothstep(0.17,0.41,0.54-cluster+0.21*grit);
    const float3 loam = float3(0.176,0.129,0.073)*(0.79+0.54*patch);
    const float grazing = saturate(0.91+1.23*fibre+0.87*(tuft-0.5));
    const float3 cover = lerp(grass,loam,gap)*(0.29+0.76*grazing+0.96*fibre+0.78*(tuft-0.5)+0.23*flake);
    const float turfHeight = grown*(0.012*shortGrass.r+0.026*longGrass.r+0.018*flake+0.021*patch);
    const float runners = beach * smoothstep(0.46,0.94,h) * smoothstep(6.7,9.0,length(xz-float2(149,-108))) *
                          smoothstep(0.42,0.77,root+0.28*flake);
    albedo = lerp(albedo,cover*(0.7+0.5*warp)*i.color.rgb,runners*(0.76-0.47*dune));
    s.albedo = lerp(albedo, max(cover,0.009)*i.color.rgb, grown);
    // Exposed strata where the vegetation cannot hold on the western bluffs.
    const float scar = smoothstep(113.0,132.0,-xz.x)*smoothstep(0.4,1.3,h)*
                       (1.0-smoothstep(0.62,0.89,s.normal.y+0.18*stain+0.09*(tuft-0.5)));
    const float ledge = valueNoise(float2(xz.x*0.27+xz.y*0.15, h*3.1+xz.y*0.24+stain));
    const float rock = stoneNoise(i.world*float3(2.4,4.6,2.4)+ledge)-0.5;
    const float cut = smoothstep(0.22,0.47,-rock-0.41*flake);
    s.albedo = lerp(s.albedo, float3(0.235,0.196,0.142) * i.color.rgb *
                    max(0.16,0.24+0.67*ledge+0.43*tuft+0.83*rock-0.41*cut+0.52*fibre+0.39*grit), scar);
    const float2 yard = (xz - quenchMaterial.params[2].xy).yx;
    if (dot(yard,yard)<48.0) {
        const float worn=abs(yard.y+0.38*sin(yard.x*0.9)+0.4*tuft);
        const float path=(1.0-smoothstep(0.51,1.48,worn+0.34*patch))*smoothstep(-2.0,0.0,yard.x)*
                         (1.0-smoothstep(2.6,6.1,yard.x));
        s.albedo=lerp(s.albedo,float3(0.245,0.164,0.085)*(0.37+tuft+0.31*bit),path);
    }
    const float street = smoothstep(81.0,98.0,xz.y) * smoothstep(1.36,1.61,h);
    const float shelter = islandShade(i.world);
    const float scrub = valueNoise(xz*0.047+0.27*patch);
    const float bare = smoothstep(0.51,0.85,scrub+0.165*(patch-0.5));
    const float3 litter = float3(0.109,0.086,0.047)*(0.55+tuft);
    const float3 soil = lerp(litter, float3(0.41,0.319,0.208),shelter*shelter);
    const float3 turf = lerp(max(cover,0.009)*float3(0.81,0.84,0.93),soil,bare*0.61);
    s.albedo = lerp(s.albedo,turf*(0.39+0.61*shelter),street*0.94);
    // North of the last lamp, the alpha channel traces foot traffic from the piers.
    if (xz.y>120.0 && h>0.55) {
        const float track = 1.0-quenchTexture3.SampleLevel(quenchSampler3,islandUV(xz),0.0).a;
        s.albedo = lerp(s.albedo,soil*(0.88+0.24*tuft),smoothstep(0.15,0.89,track+0.26*(patch-0.5)));
    }
    s.occlusion *= lerp(1.0,shelter,smoothstep(0.08,1.48,h));
    s.roughness = lerp(roughness, 0.85, grown);
    s.normal = normalize(lerp(normal, s.normal, grown));
    return relief(s,i.world,-sandDetail*(0.019*hollow+0.003*gritShadow)+beach*(0.015*warp+0.011*flake+0.004*grit)+0.019*drift+
                  scar*(0.094*rock+0.041*ledge-0.025*cut+0.019*grit+0.01*fibre)+turfHeight*(1.0-scar));
}
#endif

#define QUENCH_SURFACE sand
#include "quench/SurfaceEntries.hlsli"
