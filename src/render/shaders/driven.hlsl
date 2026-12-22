// Scene visibility. Store the minimum reversed Z, including clear pixels,
// in a tightly packed chain. Each dispatch reads only the preceding level.
#include "quench/Bindings.hlsli"

#if defined(QUENCH_ENTRY_driven_depth_cs) || defined(QUENCH_ENTRY_driven_reduce_cs)
cbuffer Level : QUENCH_UNIFORM(0) {
    uint2 sizeIn;
    uint startIn;
    uint startOut;
};
RWStructuredBuffer<float> levels : QUENCH_RW_STORAGE(0);
#if defined(QUENCH_ENTRY_driven_depth_cs)
Texture2D<float> sceneZ : QUENCH_TEXTURE(0);
SamplerState nearestZ : QUENCH_SAMPLER(0);
float readZ(uint2 p) {
    return sceneZ.SampleLevel(nearestZ, (float2(p)+.5)/float2(sizeIn), 0).r;
}
[numthreads(8,8,1)]
void driven_depth_cs(uint3 id : SV_DispatchThreadID) {
#else
float readZ(uint2 p) {
    return levels[startIn+p.y*sizeIn.x+p.x];
}
[numthreads(8,8,1)]
void driven_reduce_cs(uint3 id : SV_DispatchThreadID) {
#endif
    uint2 sizeOut = (sizeIn+1)/2;
    if (any(id.xy >= sizeOut)) return;
    uint2 a = 2*id.xy, b = min(a+1, sizeIn-1);
    levels[startOut + id.y*sizeOut.x + id.x] =
        min(min(readZ(a), readZ(b)), min(readZ(uint2(a.x,b.y)), readZ(uint2(b.x,a.y))));
}
#else
#if defined(QUENCH_ENTRY_driven_pages_clear_cs)
RWStructuredBuffer<uint> requests : QUENCH_RW_STORAGE(0);
cbuffer ClearPages : QUENCH_UNIFORM(0) { uint4 layoutInfo; };
[numthreads(64,1,1)]
void driven_pages_clear_cs(uint3 id : SV_DispatchThreadID) {
    if (id.x < layoutInfo.x) requests[id.x] = 0;
}
#elif defined(QUENCH_ENTRY_driven_scan_cs)
// One workgroup performs an exclusive scan of disjoint stripes. Stable
// reservation order keeps an over-budget view identical across frames.
RWStructuredBuffer<uint> args : QUENCH_RW_STORAGE(0);
cbuffer Scan : QUENCH_UNIFORM(0) { uint4 layoutInfo; };
groupshared uint totals[128];
[numthreads(128,1,1)]
void driven_scan_cs(uint t : SV_GroupIndex) {
    uint count = layoutInfo.x, stripe = (count+127)/128;
    uint begin = stripe*t, end = min(begin+stripe,count);
    uint sum = 0;
    for (uint i = begin; i < end; ++i)
        if (args[i*5+2] == 0xffffffffu) sum += args[i*5];
    totals[t] = sum;
    GroupMemoryBarrierWithGroupSync();
    for (uint step = 1; step < 128; step *= 2) {
        uint prev = t >= step ? totals[(t-step)&127] : 0;
        GroupMemoryBarrierWithGroupSync();
        totals[t] += prev;
        GroupMemoryBarrierWithGroupSync();
    }
    uint base = totals[t] - sum + args[count*7];
    DeviceMemoryBarrierWithGroupSync();
    if (!t) args[count*7] = min(layoutInfo.z,base+totals[127]);
    for (uint k = begin; k < end; ++k) {
        uint j = k*5;
        if (args[j+2] == 0xffffffffu) {
            uint dest = layoutInfo.y + base;
            base += args[j];
            args[j+2] = base <= layoutInfo.z ? dest : 0xffffffffu;
        }
    }
}
#else
#if defined(QUENCH_ENTRY_driven_pages_cs)
StructuredBuffer<uint> roots : QUENCH_STORAGE(0);
StructuredBuffer<float> levels : QUENCH_STORAGE(1);
RWStructuredBuffer<uint> requests : QUENCH_RW_STORAGE(0);
#else
StructuredBuffer<uint4> jobs : QUENCH_STORAGE(0);
#endif
#if defined(QUENCH_ENTRY_driven_select_cs) || defined(QUENCH_ENTRY_driven_pages_cs)
#if defined(QUENCH_ENTRY_driven_select_cs)
StructuredBuffer<uint> geometry : QUENCH_STORAGE(1);
StructuredBuffer<float> levels : QUENCH_STORAGE(2);
RWStructuredBuffer<uint2> ranges : QUENCH_RW_STORAGE(0);
#endif
cbuffer Camera : QUENCH_UNIFORM(0) {
    float4 eyeNear;
    float4 forwardTolerance;
    uint4 visibility; // frustum planes, walls, full width and height (zero for first cut)
    float4x4 vp;
    float4 rowLength;
    float4 planes[85];
    uint4 dirty[4]; // 16 rows of 32 bits, bottom to top in previous NDC
    uint4 cache; // x: baseline ranges and draw metadata match the current job layout
                 // w: second look of a frame that began with old depth
};
#if defined(QUENCH_ENTRY_driven_select_cs)
uint4 nodeRow(uint offset, uint row) {
    uint i = offset + row * 4;
    return uint4(geometry[i], geometry[i+1], geometry[i+2], geometry[i+3]);
}
#endif
bool depthHidden(float4 p, float radius) {
    if (!visibility.w) return false;
    float4 h = mul(vp, p);
    float front = h.w - radius;
    if (front <= eyeNear.w) return false;
    float2 a = h.xy - radius * rowLength.xy, b = h.xy + radius * rowLength.xy;
    float2 lo = min(a / front, a / (h.w + radius));
    float2 hi = max(b / front, b / (h.w + radius));
    // The last frame's depth: a one-pixel guard for its subpixel jitter. Never
    // clamp newly exposed geometry onto the edge of that image.
    float2 pad = rowLength.w * 2.0 / float2(visibility.zw);
    lo -= pad;
    hi += pad;
    if (any(lo <= -1) || any(hi >= 1)) return false;
    uint2 size = visibility.zw;
    uint2 l = uint2(max(0., (float2(lo.x,-hi.y)+1)*.5*size-.01))/2;
    uint2 r = min(size-1,uint2((float2(hi.x,-lo.y)+1)*.5*size+.01))/2;
    size = (size+1)/2;
    uint off = 0;
    while (any(r > l+1)) {
        l /= 2;
        r /= 2;
        off += size.x*size.y;
        size = (size+1)/2;
    }
    uint u = off + l.y*size.x, v = off + r.y*size.x;
    float farZ = min(min(levels[u+l.x], levels[u+r.x]), min(levels[v+l.x], levels[v+r.x]));
    if (farZ <= eyeNear.w / front + 1e-6) return false;
    if (rowLength.z > 0) {
        uint2 first = uint2((lo + 1) * float2(16, 8));
        uint2 last = min(uint2(31,15), uint2((hi + 1) * float2(16, 8)));
        uint mask = (0xffffffffu << first.x) & (0xffffffffu >> (31 - last.x));
        for (uint y = first.y; y <= last.y; ++y)
            if (dirty[y / 4][y % 4] & mask) return false;
    }
    return true;
}
#include "cluster_cut.hlsli"

#if defined(QUENCH_ENTRY_driven_pages_cs)
// One bit per placement, one positive IEEE float per unique page, plus a Hi-Z rejection counter.
// Positive float bits sort as unsigned integers. Shared placements never race a weaker request.
[numthreads(64,1,1)]
void driven_pages_cs(uint3 id : SV_DispatchThreadID) {
    uint i = id.x;
    if (i >= cache.x) return;
    uint j = i * 6;
    float error = asfloat(roots[j+4]) * asfloat(cache.z);
    if (error <= 0.) return;
    float4 p = float4(asfloat(roots[j]), asfloat(roots[j+1]), asfloat(roots[j+2]), 1.);
    float radius = asfloat(roots[j+3]);
    float depth = dot(p.xyz - eyeNear.xyz, forwardTolerance.xyz) - radius;
    uint group = roots[j+5];
    float tolerance = forwardTolerance.w * ((group & 0x80000000u) ? .9 : 1.);
    if (depth > eyeNear.w && error <= tolerance * depth) return;
    if (outsideView(p, radius)) return;
    if (depthHidden(p, radius)) {
        InterlockedAdd(requests[0], 1u);
        return;
    }
    InterlockedMax(requests[1 + (group & 0x7fffffffu)], asuint(error / max(eyeNear.w,depth)));
    InterlockedOr(requests[1 + cache.y + (i >> 5)], 1u << (i & 31));
}
#else
// Level-order walk for deep trees. One thread tests each reachable node once.
// Left children reuse parent slots. Right children occupy the unused upper half.
// Only a terminal writes its first leaf, so no atomics or per-view queue are needed.
groupshared uint frontier[512];
groupshared uint2 selected[512];

[numthreads(64,1,1)]
void driven_select_cs(uint t : SV_GroupIndex, uint3 group : SV_GroupID) {
    uint j = group.x*6;
    float4x4 model = transpose(float4x4(asfloat(jobs[j]), asfloat(jobs[j+1]),
                                        asfloat(jobs[j+2]), asfloat(jobs[j+3])));
    uint4 src = jobs[j+4], job = jobs[j+5];
    float scale = asfloat(src.x & 0x7fffffffu);
    if (job.y > 64) {
        for (uint k = t; k < job.y; k += 64) selected[k] = uint2(0,0);
        if (t == 0) frontier[0] = 1;
        GroupMemoryBarrierWithGroupSync();
        for (uint width = 1; width < 2*job.y; width *= 2) {
            for (uint i = t; i < width; i += 64) {
                uint next = frontier[i];
                uint2 children = uint2(0,0);
                if (next) {
                    uint leafStart;
                    bool split;
                    uint2 v = visitCluster(next-1, model, scale, src.y, leafStart, split);
                    if (split) children = v + 1;
                    else selected[leafStart] = v;
                }
                if (width < job.y) {
                    frontier[i] = children.x;
                    frontier[width+i] = children.y;
                }
            }
            GroupMemoryBarrierWithGroupSync();
        }
    }
    // Source arenas are bounded to 32M words. Use the high bit for
    // equality with the previous baseline, never as part of the offset.
    for (uint leaf = t; leaf < job.y; leaf += 64) {
        uint2 span;
        if (job.y > 64) span = selected[leaf];
        else span = chooseRange(leaf, model, scale, src.y);
        if (!visibility.w && cache.x) {
            uint2 old = ranges[job.x+leaf];
            if ((old.x & 0x7fffffffu) == span.x && old.y == span.y)
                span.x |= 0x80000000u;
        }
        // The cut follows from the camera alone and each of its nodes has a slot of its own.
        // A filled slot has therefore been drawn, unless its instance waits for the second look.
        if (cache.w && !(src.x >> 31) && ranges[job.x+leaf].y) span = uint2(0,0);
        ranges[job.x+leaf] = span;
    }
}
#endif
#else
StructuredBuffer<uint2> ranges : QUENCH_STORAGE(1);
#if defined(QUENCH_ENTRY_driven_measure_cs)
RWStructuredBuffer<uint> draws : QUENCH_RW_STORAGE(0);
#else
RWStructuredBuffer<uint> compact : QUENCH_RW_STORAGE(0);
RWStructuredBuffer<uint> draws : QUENCH_RW_STORAGE(1);
#endif
cbuffer Pack : QUENCH_UNIFORM(0) {
    uint jobCount;
    uint scratchStart;
    uint capacity;
    uint refine; // 1: the baseline seen past a depth, 2: what that left out, seen past this frame's
};
// Five words per draw, two per saved instance, then the scratch cursor.
#if defined(QUENCH_ENTRY_driven_measure_cs)
uint2 indexSpan(uint k) {
    return ranges[k] & uint2(0x7fffffffu, 0xffffffffu);
}
bool sameCut(uint a, uint b, uint n) {
    for (uint k = 0; k < n; ++k)
        if (any(indexSpan(a+k) != indexSpan(b+k))) return false;
    return true;
}
[numthreads(64,1,1)]
void driven_measure_cs(uint3 tid : SV_DispatchThreadID) {
    uint id = tid.x;
    if (id >= jobCount) return;
    uint4 src = jobs[id*6+4], job = jobs[id*6+5];
    uint n = job.y, arg = id*5, meta = jobCount*5 + id*2;
    uint run = 0, count = 0, first = 0;
    bool head = job.z == 0;
    if (job.z) {
        head = !sameCut(job.x,job.x-n,n);
        if (refine && draws[meta] != draws[meta-2]) head = true;
    }
    if (head) {
        run = 1;
        while (job.z+run < job.w) {
            if (refine && draws[meta] != draws[meta+2*run]) break;
            if (!sameCut(job.x,job.x+run*n,n)) break;
            ++run;
        }
        bool contiguous = true;
        for (uint k = 0; k < n; ++k) {
            uint2 span = indexSpan(job.x+k);
            if (!span.y) continue;
            if (!count) first = src.z + span.x;
            if (first+count != src.z+span.x) contiguous = false;
            count += span.y;
        }
        if (!contiguous) first = 0xffffffffu;
        if (refine) {
            // A flagged slice used the full mesh in the depth pass.
            // Reuse it even when the predicted proxy would be hidden.
            // The first look drew it whole, so nothing is left for a second.
            bool whole = draws[meta] >> 31;
            if (refine == 2 && whole && !(src.x >> 31)) {
                first = 0;
                count = 0;
            } else if (count == draws[meta+1] || whole) {
                first = draws[meta] & 0x7fffffffu;
                count = draws[meta+1];
            }
        }
    }
    draws[arg] = count;
    draws[arg+1] = run;
    draws[arg+2] = first;
    draws[arg+3] = 0;
    draws[arg+4] = job.z;
}
#else
groupshared uint offsets[512];
groupshared uint2 slice;
groupshared uint retained;
[numthreads(64,1,1)]
void driven_pack_cs(uint t : SV_GroupIndex, uint3 group : SV_GroupID) {
    uint id = group.x, arg = id*5, meta = jobCount*5 + id*2;
    uint4 src = jobs[id*6+4], job = jobs[id*6+5];
    uint run = draws[arg+1];
    if (!run) return;
    if (!t) slice = uint2(draws[arg+2],draws[arg]);
    GroupMemoryBarrierWithGroupSync();
    uint first = slice.x, count = slice.y;
    bool overflow = first == 0xffffffffu;
    if (overflow) {
        if (!t) {
            first = refine ? (draws[meta] & 0x7fffffffu) : src.z;
            count = refine ? draws[meta+1] : src.w;
            draws[arg+2] = first;
            draws[arg] = count;
        }
    } else if (first >= scratchStart && (!refine || first != draws[meta])) {
        if (!t) {
            uint offset = 0;
            uint matching = 0x80000000u;
            for (uint k = 0; k < job.y; ++k) {
                offsets[k] = offset;
                offset += ranges[job.x+k].y;
                matching &= ranges[job.x+k].x;
            }
            // A prefix change may have relocated a matching cut.
            retained = 0;
            if (matching) retained = draws[meta] == first ? 1u : 0u;
        }
        GroupMemoryBarrierWithGroupSync();
        if (!retained) {
            for (uint k = t/16; k < job.y; k += 4) {
                uint2 span = ranges[job.x+k];
                for (uint i = t%16; i < span.y; i += 16)
                    compact[first+offsets[k]+i] = compact[src.z+(span.x & 0x7fffffffu)+i];
            }
        }
    }
    if (!refine && !t) {
        for (uint r = 0; r < run; ++r) {
            draws[meta+r*2] = first | (overflow ? 0x80000000u : 0u);
            draws[meta+r*2+1] = count;
        }
    }
}
#endif
#endif
#endif
#endif
