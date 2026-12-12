#ifndef AETHER_OPERATION_SAMPLEPATH_HLSL
#define AETHER_OPERATION_SAMPLEPATH_HLSL

#include "../Math.hlsl"

static const uint Operation_SamplePath = 16u;

// Distance at t = (index + 1) / 32; the distance at t = 0 is implicit.
float PathDistance(SOperandResolver resolver, uint index)
{
    return resolver.ReadValue(7u + index / 4u)[index % 4u];
}

void SamplePath(
    inout SOperationExecutor executor,
    SOperandResolver resolver,
    inout SOperationExecutorContext context
)
{
    float2 interval = resolver.ReadValue(4u).xy;
    float phase = resolver.ReadScalar(5u);
    uint sample = resolver.ReadUInt(6u);

    if (!isfinite(phase) || interval.y <= interval.x || sample > 1u)
        return;

    if (phase < interval.x || phase >= interval.y)
        return;

    float distance = (phase - interval.x) / (interval.y - interval.x);

    // Binary search in the table built on the CPU; no curve-length integration per spawn.
    uint lower = 0u;
    uint upper = 32u;

    [loop]
    while (lower < upper)
    {
        uint middle = (lower + upper) / 2u;
        if (PathDistance(resolver, middle) < distance)
            lower = middle + 1u;
        else
            upper = middle;
    }

    uint index = min(lower, 31u);
    float start = index == 0u ? 0.0 : PathDistance(resolver, index - 1u);
    float span = PathDistance(resolver, index) - start;
    float fraction = span > 0.0 ? (distance - start) / span : 0.0;
    float t = (float(index) + fraction) / 32.0;
    float u = 1.0 - t;

    float3 p0 = resolver.ReadVector3(0u);
    float3 p1 = resolver.ReadVector3(1u);
    float3 p2 = resolver.ReadVector3(2u);
    float3 p3 = resolver.ReadVector3(3u);

    float4 value;
    if (sample == 0u)
    {
        float3 position = u * u * u * p0 +
            3.0 * u * u * t * p1 +
            3.0 * u * t * t * p2 +
            t * t * t * p3;
        value = float4(position, 1);
    }
    else
    {
        float3 derivative = 3.0 * u * u * (p1 - p0) +
            6.0 * u * t * (p2 - p1) +
            3.0 * t * t * (p3 - p2);
        float3 tangent = SafeNormalize(derivative, SafeNormalize(p3 - p0, float3(1, 0, 0)));
        value = float4(tangent, 0);
    }

    SetAttribute(context.Attributes, resolver.Operation.Target, value);
}

#endif
