// The leaves of a cut-out mesh as solid triangles (render::detail::RayTracing), for the rays that gather diffuse light
// (QUENCH_RT_MASK_LIGHT): each triangle is drawn together around the middle of what its texture covers, down to the
// size of that part. A crown stops as much light as before and in the same places, and a ray crosses it without asking
// the texture at every leaf, which took most of the rays' time.

#include "quench/Bindings.hlsli"

#include "RayTracingUniforms.h"

#if defined(QUENCH_ENTRY_ray_thin_cs)
cbuffer RayThinBlock : QUENCH_UNIFORM(0) {
    RayThinUniforms thin;
};
Texture2D<float4> coverTex : QUENCH_TEXTURE(0);
SamplerState coverSampler : QUENCH_SAMPLER(0);
StructuredBuffer<uint> rtVertices : QUENCH_STORAGE(1);
StructuredBuffer<uint> rtIndices : QUENCH_STORAGE(2);
RWStructuredBuffer<uint> solid : QUENCH_RW_STORAGE(0);

#include "RigidVertex.hlsli"

// The target holds a mesh's indices, three words a triangle, then its corners, nine words a triangle: no triangle
// shares a corner any more. The triangles keep their numbers, so that a hit finds its surface in the mesh's own tables.
[numthreads(QUENCH_RT_THIN_GROUP, 1, 1)]
void ray_thin_cs(uint3 id : SV_DispatchThreadID) {
    const uint triangles = uint(thin.mesh.z);
    if (id.x >= triangles) return;
    const uint vertices = asuint(thin.mesh.y);
    float3 corner[3];
    float2 uv[3];
    float alpha[3];
    [unroll] for (uint c = 0u; c < 3u; ++c) {
        const uint v = rtIndices[asuint(thin.mesh.x) + id.x * 3u + c];
        corner[c] = rtRigidRow(vertices, v, 0u).xyz;
        uv[c] = rtRigidRow(vertices, v, 1u).zw;
        alpha[c] = rtRigidRow(vertices, v, 2u).w * thin.cut.y;
    }
    // 28 places spread evenly over the triangle, read at the level where each stands for its share of the texels.
    const float2 along = (uv[1] - uv[0]) * thin.cut.zw, across = (uv[2] - uv[0]) * thin.cut.zw;
    const float texels = 0.5 * abs(along.x * across.y - along.y * across.x);
    const float level = max(0.5 * log2(max(texels / 28.0, 1.0)), 0.0);
    float covered = 0.0;
    float2 middle = float2(0.0, 0.0);
    [loop] for (uint i = 0u; i < 7u; ++i) {
        [loop] for (uint j = 0u; j < 7u - i; ++j) {
            const float2 b = (float2(float(i), float(j)) + 1.0 / 3.0) / 7.0;
            const float3 w = float3(1.0 - b.x - b.y, b);
            const float a = coverTex.SampleLevel(coverSampler, uv[0] * w.x + uv[1] * w.y + uv[2] * w.z, level).a;
            if (a * (alpha[0] * w.x + alpha[1] * w.y + alpha[2] * w.z) < thin.cut.x) continue;
            covered += 1.0;
            middle += b;
        }
    }
    middle = covered > 0.0 ? middle / covered : float2(1.0, 1.0) / 3.0;
    const float size = sqrt(covered / 28.0); // nothing covered: a point, which no ray meets
    const float3 centre = (corner[0] + corner[1] + corner[2]) / 3.0;
    const float3 to = corner[0] * (1.0 - middle.x - middle.y) + corner[1] * middle.x + corner[2] * middle.y;
    const uint first = asuint(thin.mesh.w);
    [unroll] for (uint k = 0u; k < 3u; ++k) {
        const uint n = id.x * 3u + k;
        solid[first + n] = n;
        const uint3 p = asuint(to + (corner[k] - centre) * size);
        const uint at = first + (triangles + n) * 3u;
        solid[at] = p.x;
        solid[at + 1u] = p.y;
        solid[at + 2u] = p.z;
    }
}
#endif
