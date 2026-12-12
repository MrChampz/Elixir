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
    float Alive;
};
[[vk::push_constant]] ConstantBuffer<STestParameters> pc;

[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    SOperationExecutor executor = CreateOperationExecutor(operands, constants, parameters);
    SOperationExecutorContext context = (SOperationExecutorContext)0;
    context.Attributes = EmptyAttributeTable();
    context.Attributes.Position = float4(3.25, -4.5, 5.75, pc.Alive);
    context.Attributes.Tangent = float4(0, 0, 1, 0);
    context.Attributes.Velocity = float4(4, 5, 6, 0);
    context.Attributes.Color = float4(0.25, -0.5, 1.75, 1.5);
    context.Attributes.Temp0 = float4(pc.Time, 0, 0, 0);
    context.Attributes.Temp1 = float4(3, -4, 5, 6);
    context.DynamicInputs.EmissionTime = pc.Time;
    uint count, stride;
    operations.GetDimensions(count, stride);
    for (uint index = 0u; index < count; ++index)
        executor.Execute(operations[index], context);

    SGPUParticle state = StoreAttributes((SGPUParticle)0, context.Attributes, 0);
    results[0] = context.Attributes.Position;
    results[1] = context.Attributes.Tangent;
    results[2] = context.Attributes.Velocity;
    results[3] = context.Attributes.Color;
    results[4] = context.Attributes.Temp1;
    results[5] = float4(state.Alive, 0, 0, 0);
}
