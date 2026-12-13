// The town's static sky visibility at grade and 4 and 8 metres above it (Waterfront::shelter).
// Blend out at the top and the edges. World positions follow the moving leaves through the volume.
float2 islandUV(float2 p) {
    return (p + float2(192,152)) * float2(2.0,1.5) / float2(1280,2048);
}

float islandShade(float3 p) {
    const float2 uv = islandUV(p.xz);
    const float edge = saturate(min(min(uv.x,uv.y),min(1.0-uv.x,1.0-uv.y))*32.0);
    const float3 cover = quenchTexture3.SampleLevel(quenchSampler3,uv,0.0).rgb;
    const float h = (p.y-1.65)*0.25;
    const float lower = lerp(cover.r,cover.g,smoothstep(0.0,1.0,h));
    const float upper = lerp(cover.b,1.0,smoothstep(2.0,3.0,h));
    return lerp(1.0,lerp(lower,upper,smoothstep(1.0,2.0,h)),edge);
}
