// Common cut and visibility tests for both indirect backends.
bool outsideView(float4 p, float radius) {
    for (uint i = 0; i < visibility.x; ++i)
        if (dot(planes[i], p) < -radius) return true;
    for (uint w = 0; w < visibility.y; ++w) {
        bool behind = true;
        for (uint f = 0; f < 5; ++f)
            if (dot(planes[5 + w * 5 + f], p) <= radius + 0.002) {
                behind = false;
                break;
            }
        if (behind) return true;
    }
    return false;
}

#ifndef QUENCH_ENTRY_driven_pages_cs
bool hidden(float4 p, float radius) {
    return outsideView(p, radius) || depthHidden(p, radius);
}

// Return child indices for a split, otherwise a source range (empty if hidden).
uint2 visitCluster(uint node, float4x4 model, float scale, uint base, out uint firstLeaf, out bool split) {
    float4 sphere = asfloat(nodeRow(base, 3 * node));
    uint4 bounds = nodeRow(base, 3 * node + 1);
    uint4 links = nodeRow(base, 3 * node + 2);
    firstLeaf = bounds.w;
    split = false;
    float3 center = mul(model, float4(sphere.xyz, 1)).xyz;
    float3 h = asfloat(bounds.xyz);
    float radius = length(float3(dot(abs(model[0].xyz), h), dot(abs(model[1].xyz), h), dot(abs(model[2].xyz), h)));
    if (hidden(float4(center, 1), radius)) return uint2(0, 0);
    float depth = dot(center - eyeNear.xyz, forwardTolerance.xyz) - radius;
    split = links.z && (!links.y || depth <= eyeNear.w || sphere.w * scale > forwardTolerance.w * depth);
    return split ? links.zw : links.xy;
}

uint2 chooseRange(uint leaf, float4x4 model, float scale, uint base) {
    uint node = 0;
    for (;;) {
        uint firstLeaf;
        bool split;
        uint2 value = visitCluster(node, model, scale, base, firstLeaf, split);
        if (!split) return firstLeaf == leaf ? value : uint2(0, 0);
        node = leaf < nodeRow(base, 3 * value.y + 1).w ? value.x : value.y;
    }
}

#endif
