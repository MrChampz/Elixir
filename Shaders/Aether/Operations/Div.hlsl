#ifndef AETHER_OPERATION_DIV_HLSL
#define AETHER_OPERATION_DIV_HLSL

static const uint Operation_Div = 19u;

void Div(
    inout SOperationExecutor executor,
    SOperandResolver resolver,
    inout SOperationExecutorContext context
)
{
    float4 value = GetAttribute(context.Attributes, resolver.Operation.Target);

    float4 divisor = resolver.ReadValue(0u);
    if (GetOperandFormat(resolver.GetOperandReference(0u)) == OperandFormat_Float)
        divisor = divisor.xxxx;

    // A zero divisor produces zero in the corresponding component.
    float4 quotient = 0.0;

    [unroll]
    for (uint component = 0u; component < 4u; ++component)
    {
        if (divisor[component] != 0.0)
            quotient[component] = value[component] / divisor[component];
    }

    if (resolver.Operation.Target == ParticleAttribute_Position)
        quotient.w = value.w;

    SetAttribute(context.Attributes, resolver.Operation.Target, quotient);
}

#endif
