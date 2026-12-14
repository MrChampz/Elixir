#include "SurfaceContacts.hlsl"
struct Parameters
{
    uint Count;
    uint Bodies;
    uint Layers;
    uint InterpolateNormals;
};
[[vk::push_constant]] ConstantBuffer<Parameters> pc;
[[vk::binding(0, 0)]] StructuredBuffer<float4> SourcePositions;
[[vk::binding(1, 0)]] StructuredBuffer<uint4> SurfaceBindingIds;
[[vk::binding(2, 0)]] StructuredBuffer<float4> SurfaceBindingWeights;
[[vk::binding(7, 0)]] StructuredBuffer<float4> RestPosBuf;
[[vk::binding(3, 0)]] RWStructuredBuffer<float4> SurfacePositions;
[[vk::binding(8, 0)]] StructuredBuffer<float4> SourceNormals;
[[vk::binding(9, 0)]] RWStructuredBuffer<float4> SurfaceNormals;
[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.Count)
        return;
    uint4 ids = SurfaceBindingIds[id.x];
    float4 w = SurfaceBindingWeights[id.x];
    float3 p = w.x * SourcePositions[ids.x].xyz + w.y * SourcePositions[ids.y].xyz +
               w.z * SourcePositions[ids.z].xyz + w.w * SourcePositions[ids.w].xyz;
    // Keep smoothing within a fraction of the physical contact separation.
    float3 midpoint = (SourcePositions[ids.x].xyz + SourcePositions[ids.y].xyz) * .5;
    float3 offset = p - midpoint;
    float limit = dat.BoxHalf.w * .5;
    p = midpoint + offset * min(1.0, limit / max(length(offset), 1e-8));
    p = RemoveRigidEnvelope(p, pc.Bodies);
    float layer = pc.Layers > 1 ? RestPosBuf[ids.x].w : 0;
    float skin = dat.BoxHalf.w * 2 * (layer + 1);
    SurfacePositions[id.x] = float4(ProjectSurface(p, pc.Bodies, skin, dat.RigidSkin, 0, 0), 1);
    if (pc.InterpolateNormals != 0)
    {
        float3 value = w.x * SourceNormals[ids.x].xyz + w.y * SourceNormals[ids.y].xyz +
                       w.z * SourceNormals[ids.z].xyz + w.w * SourceNormals[ids.w].xyz;
        float square = dot(value, value);
        float3 normal = all(isfinite(value)) && isfinite(square) && square > 1e-12
                            ? value * rsqrt(square) : SourceNormals[ids.x].xyz;
        SurfaceNormals[id.x] = float4(normal, 0);
    }
}
