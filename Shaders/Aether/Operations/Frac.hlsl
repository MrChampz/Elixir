#ifndef AETHER_OPERATION_FRAC_HLSL
#define AETHER_OPERATION_FRAC_HLSL

static const uint Operation_Frac = 20u;

// Rounding a small negative input must not produce the exclusive upper bound.
static const float MaxFraction = 0.99999994f;

void Frac(
    inout SOperationExecutor executor,
    SOperandResolver resolver,
    inout SOperationExecutorContext context
)
{
    float4 value = resolver.ReadValue(0u);
    float4 fraction = value;

    [unroll]
    for (uint component = 0u; component < 4u; ++component)
    {
        if (isfinite(value[component]))
            fraction[component] = min(frac(value[component]), MaxFraction);   
    }

    if (resolver.Operation.Target == ParticleAttribute_Position)
        fraction.w = context.Attributes.Position.w;

    SetAttribute(context.Attributes, resolver.Operation.Target, fraction);
}

#endif
