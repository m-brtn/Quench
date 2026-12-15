// One indexed indirect draw per contiguous triangle group. Keep order for coplanar surfaces.
// Two uint4 rows per MeshCluster (centre.xyz, half.x | half.yz, first index, index count).
#include "quench/Bindings.hlsli"

StructuredBuffer<uint4> groups : QUENCH_STORAGE(0);
RWStructuredBuffer<uint> arguments : QUENCH_RW_STORAGE(0);
cbuffer ClusterBlock : QUENCH_UNIFORM(0) {
    float4x4 objectToClip;
    uint4 range;
};

[numthreads(64, 1, 1)]
void clusters_cs(uint3 id : SV_DispatchThreadID) {
    if (id.x >= range.y) return;
    uint4 a = groups[id.x*2], b = groups[id.x*2+1];
    float4 p = mul(objectToClip, float4(asfloat(a.xyz), 1.0));
    float3 h = asfloat(uint3(a.w, b.xy));
    float4 extent = float4(dot(abs(objectToClip[0].xyz), h), dot(abs(objectToClip[1].xyz), h),
                           dot(abs(objectToClip[2].xyz), h), dot(abs(objectToClip[3].xyz), h));
    // Infinite reversed camera depth and clamped sun depth both reject z > w only.
    float w = p.w + extent.w + 0.0001;
    bool outside = any(abs(p.xy) > w + extent.xy) || p.z > w + extent.z;
    uint i = (range.x + id.x)*5;
    arguments[i] = outside ? 0u : b.w;
    arguments[i+1] = 1u;
    arguments[i+2] = b.z;
    arguments[i+3] = 0u;
    arguments[i+4] = 0u;
}
