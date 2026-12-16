// One group per compatible run of rigid instances. Each leaf follows the path from the root to its own
// interval. The first leaf of a selected subtree emits that subtree exactly once.
// A parallel scan gives disjoint, ordered destinations without atomics or readback.
#include "quench/Bindings.hlsli"

StructuredBuffer<uint4> jobs : QUENCH_STORAGE(0);
StructuredBuffer<uint> geometry : QUENCH_STORAGE(1);
RWStructuredBuffer<uint> compact : QUENCH_RW_STORAGE(0);
RWStructuredBuffer<uint> draws : QUENCH_RW_STORAGE(1);
cbuffer LodCamera : QUENCH_UNIFORM(0) {
    float4 eyeNear;
    float4 forwardTolerance;
    uint4 visibility; // frustum planes, walls, depth offset in uint4 rows, level zero width
    float4x4 vp;
    float4 rowLength;
    float4 planes[85]; // 5 frustum planes, then 5 per wall
};
// The arena holds the packed nodes followed by source indices for each distinct mesh.
uint4 nodeRow(uint offset, uint row) {
    uint i = offset + row * 4;
    return uint4(geometry[i], geometry[i+1], geometry[i+2], geometry[i+3]);
}
float depthAt(uint index) {
    return asfloat(jobs[visibility.z + index / 4][index % 4]);
}
bool depthHidden(float4 p, float radius) {
    if (!visibility.w) return false;
    float4 h = mul(vp, p);
    float front = h.w - radius;
    if (front <= .002) return false;
    float2 a = h.xy - radius * rowLength.xy, b = h.xy + radius * rowLength.xy;
    float2 lo = min(a / front, a / (h.w + radius));
    float2 hi = max(b / front, b / (h.w + radius));
    if (any(lo <= -1) || any(hi >= 1)) return false;
    uint w = visibility.w, offset = 0;
    uint2 l = uint2(clamp((lo + 1) * (.5 * w) - .001, 0., float(w-1)));
    uint2 r = uint2(clamp((hi + 1) * (.5 * w) + .001, 0., float(w-1)));
    while (r.x-l.x > 1 || r.y-l.y > 1) {
        l /= 2;
        r /= 2;
        offset += w*w;
        w /= 2;
    }
    return front > .002 + max(max(depthAt(offset+l.y*w+l.x),depthAt(offset+l.y*w+r.x)),
                               max(depthAt(offset+r.y*w+l.x),depthAt(offset+r.y*w+r.x)));
}

#include "cluster_cut.hlsli"

groupshared uint totals[128];
groupshared uint3 spans[512];

[numthreads(128, 1, 1)]
void cluster_lod_cs(uint t : SV_GroupIndex, uint3 group : SV_GroupID) {
    uint j = group.x * 6;
    float4x4 model = transpose(float4x4(asfloat(jobs[j]), asfloat(jobs[j+1]),
                                        asfloat(jobs[j+2]), asfloat(jobs[j+3])));
    uint4 src = jobs[j+4]; // scale bits, tree offset, index offset, instance count
    uint4 job = jobs[j+5]; // destination, argument number, leaf/span count, 1 + matched span offset
    uint width = (job.z + 127) / 128;
    uint first = t * width;
    uint end = min(first + width, job.z);
    uint size = 0;
    for (uint leaf = first; leaf < end; ++leaf) {
        uint2 range;
        if (job.w) range = jobs[job.w - 1 + leaf].xy;
        else range = chooseRange(leaf, model, asfloat(src.x), src.y);
        spans[leaf] = uint3(range, size);
        size += range.y;
    }
    totals[t] = size;
    GroupMemoryBarrierWithGroupSync();
    uint workers = (job.z + width - 1) / width;
    for (uint step = 1; step < workers; step *= 2) {
        uint prev = t >= step ? totals[(t - step) & 127] : 0;
        GroupMemoryBarrierWithGroupSync();
        totals[t] += prev;
        GroupMemoryBarrierWithGroupSync();
    }
    if (!t) {
        uint arg = job.y * 5;
        draws[arg] = totals[workers - 1];
        draws[arg + 1] = src.w;
        draws[arg + 2] = job.x;
        draws[arg + 3] = 0;
        draws[arg + 4] = 0;
    }
    // Cooperate on a range even when all leaves selected the same coarse node.
    uint lanes = job.z <= 1 ? 128 : job.z <= 2 ? 64 : job.z <= 4 ? 32 : 16;
    for (uint n = t / lanes; n < job.z; n += 128 / lanes) {
        uint3 span = spans[n];
        uint owner = n / width;
        uint dst = job.x + span.z + (owner ? totals[(owner - 1) & 127] : 0);
        for (uint i = t % lanes; i < span.y; i += lanes)
            compact[dst + i] = geometry[src.z + span.x + i];
    }
}
