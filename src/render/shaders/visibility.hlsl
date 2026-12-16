// Opaque native lists only. Slot IDs are exact in R32F. Zero is background.
// Resolve indirect runs before the standard materials execute. Shared runs
// survive when any instance owns pixels, including non-leading instances.
#include "quench/Bindings.hlsli"
#if defined(QUENCH_ENTRY_visibility_vs) || defined(QUENCH_ENTRY_visibility_fs)
struct Owner {
    float4 position : SV_Position;
    nointerpolation float slot : TEXCOORD0;
};
#if defined(QUENCH_ENTRY_visibility_vs)
#include "quench/Frame.hlsli"
#include "quench/SceneUniforms.h"
StructuredBuffer<InstanceData> instances : QUENCH_STORAGE(0);
cbuffer Draw : QUENCH_UNIFORM(1) { DrawUniforms draw; };
Owner visibility_vs(float3 position : TEXCOORD0, uint instance : SV_InstanceID) {
    Owner o;
    InstanceData inst = instances[uint(draw.info.x) + instance];
    o.position = mul(quenchFrame.viewProj, mul(inst.model, float4(position, 1)));
    o.slot = draw.info.y + instance + 1;
    return o;
}
#else
float visibility_fs(Owner v) : SV_Target0 { return v.slot; }
#endif
#else
cbuffer View : QUENCH_UNIFORM(0) { uint4 layoutInfo; };
RWStructuredBuffer<uint> args : QUENCH_RW_STORAGE(0);
#if defined(QUENCH_ENTRY_visibility_reset_cs)
[numthreads(64,1,1)]
void visibility_reset_cs(uint3 id : SV_DispatchThreadID) {
    if (id.x < layoutInfo.z) args[layoutInfo.z*5 + id.x] = 0;
}
#elif defined(QUENCH_ENTRY_visibility_mark_cs)
Texture2D<float> owners : QUENCH_TEXTURE(0);
SamplerState nearestOwner : QUENCH_SAMPLER(0);
[numthreads(8,8,1)]
void visibility_mark_cs(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= layoutInfo.xy)) return;
    uint slot = uint(owners.SampleLevel(nearestOwner, (float2(id.xy)+.5) / float2(layoutInfo.xy), 0).r);
    if (slot && slot <= layoutInfo.z) InterlockedOr(args[layoutInfo.z*5 + slot-1], 1u);
}
#else
[numthreads(64,1,1)]
void visibility_filter_cs(uint3 id : SV_DispatchThreadID) {
    if (id.x >= layoutInfo.z) return;
    uint count = args[id.x*5+1];
    for (uint i = 0; i < count; ++i)
        if (args[layoutInfo.z*5 + id.x+i]) return;
    args[id.x*5] = 0;
}
#endif
#endif
