#include "SurfaceContacts.hlsl"
struct Parameters
{
    uint Count, Bodies;
    uint Final;
    uint Reserved;
};
[[vk::push_constant]] ConstantBuffer<Parameters> pc;
[[vk::binding(0, 0)]] StructuredBuffer<float4> SourcePositions;
[[vk::binding(1, 0)]] StructuredBuffer<uint2> SurfaceBindingIds;
[[vk::binding(3, 0)]] RWStructuredBuffer<float4> SurfacePositions;
[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.Count)
        return;
    uint2 ids = SurfaceBindingIds[id.x];
    float3 midpoint = (SourcePositions[ids.x].xyz + SourcePositions[ids.y].xyz) * .5;
    // Dense rigid contact needs only a small allowance above the physical clearance.
    float skin = dat.BoxHalf.w * (pc.Bodies > 0 ? 1.25 : 3);
    float transition = pc.Final != 0 && pc.Bodies > 0 ? dat.BoxHalf.w * .08 : 0;
    SurfacePositions[id.x] =
        float4(ProjectSurface(midpoint, pc.Bodies, skin, skin, transition), 1);
}
