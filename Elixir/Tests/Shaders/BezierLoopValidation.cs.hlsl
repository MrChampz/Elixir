#include "../../../Shaders/Aether/ParticleData.hlsl"
#include "../../../Shaders/Aether/ParticleAttributes.hlsl"
#include "../../../Shaders/Aether/Operation.hlsl"

[[vk::binding(0, 0)]] StructuredBuffer<SGPUOperation> operations;
[[vk::binding(1, 0)]] StructuredBuffer<uint> operands;
[[vk::binding(2, 0)]] ByteAddressBuffer constants;
[[vk::binding(3, 0)]] ByteAddressBuffer parameters;
[[vk::binding(4, 0)]] RWStructuredBuffer<float4> results;

#include "../../../Shaders/Aether/OperationExecutor.hlsl"

struct STestParameters
{
    float Time;
    float SpawnRate;
    uint SpawnCount;
    uint Padding;
};
[[vk::push_constant]] ConstantBuffer<STestParameters> pc;

[numthreads(32, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.SpawnCount) return;
    SOperationExecutor executor = CreateOperationExecutor(operands, constants, parameters);
    SOperationExecutorContext context = (SOperationExecutorContext)0;
    context.Attributes.Velocity = float4(4, 5, 6, 0);
    context.Time = pc.Time;
    context.SpawnRate = pc.SpawnRate;
    context.SpawnCount = pc.SpawnCount;
    context.SpawnOrder = id.x;
    context.DynamicInputs.EmissionTime = CalculateEmissionTime(
        pc.Time,
        pc.SpawnCount,
        id.x,
        pc.SpawnRate
    );
    uint count, stride;
    operations.GetDimensions(count, stride);
    uint sideEffects = 0u;
    for (uint index = 0; index < count; ++index)
    {
        float4 position = context.Attributes.Position;
        float4 tangent = context.Attributes.Tangent;
        float4 velocity = context.Attributes.Velocity;
        float4 phase = context.Attributes.Temp0;
        SGPUOperation operation = operations[index];
        executor.Execute(operation, context);
        if (operation.Type != Operation_SamplePath) continue;
        if (operation.Target != ParticleAttribute_Position &&
            any(position != context.Attributes.Position)) ++sideEffects;
        if (operation.Target != ParticleAttribute_Tangent &&
            any(tangent != context.Attributes.Tangent)) ++sideEffects;
        if (any(velocity != context.Attributes.Velocity)) ++sideEffects;
        if (any(phase != context.Attributes.Temp0)) ++sideEffects;
    }
    context.Attributes.Velocity.w = float(sideEffects);
    results[id.x * 3] = context.Attributes.Position;
    results[id.x * 3 + 1] = context.Attributes.Tangent;
    results[id.x * 3 + 2] = context.Attributes.Velocity;
}
