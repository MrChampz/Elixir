struct Parameters
{
    uint Count;
    uint Tearing;
    uint2 Reserved;
};
[[vk::push_constant]] ConstantBuffer<Parameters> pc;
[[vk::binding(0, 0)]] StructuredBuffer<float4> SurfacePositions;
[[vk::binding(1, 0)]] StructuredBuffer<uint> SurfaceTriangles;
[[vk::binding(2, 0)]] StructuredBuffer<uint> SurfaceRows;
[[vk::binding(3, 0)]] StructuredBuffer<uint> SurfaceFaces;
[[vk::binding(4, 0)]] StructuredBuffer<float> FaceAreaBuf;
[[vk::binding(5, 0)]] RWStructuredBuffer<float4> SurfaceNormals;
[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID)
{
    uint i = id.x;
    if (i >= pc.Count)
        return;
    float3 value = 0;
    for (uint e = SurfaceRows[i]; e < SurfaceRows[i + 1]; ++e)
    {
        uint face = SurfaceFaces[e];
        if (pc.Tearing != 0 && FaceAreaBuf[face] <= 0)
            continue;
        uint a = SurfaceTriangles[face * 3];
        uint b = SurfaceTriangles[face * 3 + 1];
        uint c = SurfaceTriangles[face * 3 + 2];
        value += cross(
            SurfacePositions[b].xyz - SurfacePositions[a].xyz,
            SurfacePositions[c].xyz - SurfacePositions[a].xyz
        );
    }
    float magnitude = length(value);
    SurfaceNormals[i] = float4(
        all(isfinite(value)) && magnitude > 1e-10 ? value / magnitude : float3(0, 1, 0), 0
    );
}
