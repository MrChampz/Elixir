#include "SurfaceContacts.hlsl"
struct Parameters
{
    uint Count, Bodies;
    uint Final;
    uint InterpolateNormals;
};
[[vk::push_constant]] ConstantBuffer<Parameters> pc;
[[vk::binding(0, 0)]] StructuredBuffer<float4> SourcePositions;
[[vk::binding(1, 0)]] StructuredBuffer<uint2> SurfaceBindingIds;
[[vk::binding(2, 0)]] StructuredBuffer<float4> SourceNormals;
[[vk::binding(3, 0)]] RWStructuredBuffer<float4> SurfacePositions;
[[vk::binding(7, 0)]] RWStructuredBuffer<float4> SurfaceNormals;
[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.Count)
        return;
    uint2 ids = SurfaceBindingIds[id.x];
    float3 midpoint = (SourcePositions[ids.x].xyz + SourcePositions[ids.y].xyz) * .5;
    // Dense rigid contact needs only a small allowance above the physical clearance.
    float padding = dat.RigidSkin < dat.BoxHalf.w ? 1.5 : 1.25;
    float skin = pc.Bodies > 0 ? dat.RigidSkin * padding : dat.BoxHalf.w * 3;
    float transition = pc.Final != 0 && pc.Bodies > 0 ? dat.RigidSkin * .08 : 0;
    // New edge vertices need room for triangle chords around sharp rigid corners.
    float cornerPadding = ids.x != ids.y && dat.RigidSkin < dat.BoxHalf.w ? skin * 1.25 : 0;
    SurfacePositions[id.x] =
        float4(ProjectSurface(midpoint, pc.Bodies, skin, skin, transition, cornerPadding), 1);
    if (pc.InterpolateNormals != 0)
    {
        float3 value = SourceNormals[ids.x].xyz + SourceNormals[ids.y].xyz;
        float square = dot(value, value);
        float3 normal = square > 1e-12 ? value * rsqrt(square) : SourceNormals[ids.x].xyz;
        SurfaceNormals[id.x] = float4(normal, 0);
    }
}
