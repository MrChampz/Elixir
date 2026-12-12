struct Parameters
{
    uint Count;
    uint3 Reserved;
};
[[vk::push_constant]] ConstantBuffer<Parameters> pc;
[[vk::binding(0, 0)]] StructuredBuffer<float4> SourcePositions;
[[vk::binding(1, 0)]] StructuredBuffer<uint4> SurfaceBindingIds;
[[vk::binding(2, 0)]] StructuredBuffer<float4> SurfaceBindingWeights;
[[vk::binding(3, 0)]] RWStructuredBuffer<float4> SurfacePositions;
[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.Count)
        return;
    uint4 ids = SurfaceBindingIds[id.x];
    float4 w = SurfaceBindingWeights[id.x];
    float3 p = w.x * SourcePositions[ids.x].xyz + w.y * SourcePositions[ids.y].xyz +
               w.z * SourcePositions[ids.z].xyz + w.w * SourcePositions[ids.w].xyz;
    SurfacePositions[id.x] = float4(p, 1);
}
