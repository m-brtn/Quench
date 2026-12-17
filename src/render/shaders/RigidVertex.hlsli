// Vertex offsets count 32-bit words. Bit 31 identifies CompactVertex.
// Reconstruct the same four rows as the raster vertex inputs, including handedness.
uint4 rtUnpack16(uint j) {
    uint2 words = uint2(rtVertices[j], rtVertices[j + 1u]);
    return uint4(words.x & 65535u, words.x >> 16u, words.y & 65535u, words.y >> 16u);
}
float4 rtDirection(uint j) {
    int4 v = int4(rtUnpack16(j) << 16u) >> 16;
    return max(float4(v) / 32767., -1.);
}
float4 rtRigidRow(uint base, uint vertex, uint n) {
    if ((base & 0x80000000u) == 0u) {
        uint j = base + vertex * 16u + n * 4u;
        return asfloat(uint4(rtVertices[j], rtVertices[j+1u], rtVertices[j+2u], rtVertices[j+3u]));
    }
    uint j = (base & 0x7fffffffu) + vertex * 11u;
    if (n == 2u) return f16tof32(rtUnpack16(j + 3u));
    if (n == 3u) return rtDirection(j + 9u);
    float3 normal = rtDirection(j + 7u).xyz;
    if (n == 1u) return float4(normal.yz, asfloat(uint2(rtVertices[j + 5u], rtVertices[j + 6u])));
    return float4(asfloat(uint3(rtVertices[j], rtVertices[j + 1u], rtVertices[j + 2u])), normal.x);
}
