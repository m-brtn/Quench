// Same four float4 rows as skin_cs. The vertex entries bypass the function when reading this buffer.
StructuredBuffer<float4> quenchRest : QUENCH_STORAGE(0);
RWStructuredBuffer<float4> quenchDeformed : QUENCH_RW_STORAGE(0);
cbuffer QuenchDeformBlock : QUENCH_UNIFORM(1) {
    InstanceData quenchDeformInstance;
    uint4 quenchRange;
};

[numthreads(64, 1, 1)]
void surface_deform_cs(uint3 id : SV_DispatchThreadID) {
    if (id.x >= quenchRange.x) return;
    uint i = 4 * id.x;
    float4 a = quenchRest[i], b = quenchRest[i+1];
    QuenchVertexIn v;
    v.position = a.xyz;
    v.normal = float3(a.w, b.xy);
    v.uv = b.zw;
    v.color = quenchRest[i+2];
    v.tangent = quenchRest[i+3];
    QUENCH_SURFACE_VERTEX(v, quenchDeformInstance);
    uint o = i + 4 * quenchRange.y;
    quenchDeformed[o] = float4(v.position, v.normal.x);
    quenchDeformed[o+1] = float4(v.normal.yz, v.uv);
    quenchDeformed[o+2] = v.color;
    quenchDeformed[o+3] = v.tangent;
}
