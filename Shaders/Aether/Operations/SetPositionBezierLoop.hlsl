#ifndef AETHER_OPERATION_SETPOSITIONBEZIERLOOP_HLSL
#define AETHER_OPERATION_SETPOSITIONBEZIERLOOP_HLSL

#include "../Math.hlsl"

static const uint Operation_SetPositionBezierLoop = 22u;

// Keep a phase rounded to one inside the final exclusive-end segment.
static const float MaxLoopPhase = 0.99999994f;

// Distance at t = (index + 1) / 32; the distance at t = 0 is implicit.
float BezierDistance(SOperandResolver resolver, uint index)
{
    return resolver.ReadValue(5u + index / 4u)[index % 4u];
}

void SetPositionBezierLoop(
    inout SOperationExecutor executor,
    SOperandResolver resolver,
    inout SOperationExecutorContext context
)
{
    float4 timing = resolver.ReadValue(4u);
    float timeOffset = float(context.SpawnCount - 1u - context.SpawnOrder) /
        max(context.SpawnRate, 0.001);
    
    float cycles = (context.Time - timeOffset + timing.y) / timing.x;
    if (!isfinite(cycles)) return;

    float phase = min(frac(cycles), MaxLoopPhase);
    if (phase < timing.z || phase >= timing.w) return;

    float distance = (phase - timing.z) / (timing.w - timing.z);

    // Binary search in the table built on the CPU; no curve-length integration per spawn.
    uint lower = 0u;
    uint upper = 32u;

    [loop]
    while (lower < upper)
    {
        uint middle = (lower + upper) / 2u;
        if (BezierDistance(resolver, middle) < distance)
            lower = middle + 1u;
        else
            upper = middle;
    }

    uint index = min(lower, 31u);
    float start = index == 0u ? 0.0 : BezierDistance(resolver, index - 1u);
    float span = BezierDistance(resolver, index) - start;
    float fraction = span > 0.0 ? (distance - start) / span : 0.0;
    float t = (float(index) + fraction) / 32.0;
    float u = 1.0 - t;

    float3 p0 = resolver.ReadVector3(0u);
    float3 p1 = resolver.ReadVector3(1u);
    float3 p2 = resolver.ReadVector3(2u);
    float3 p3 = resolver.ReadVector3(3u);

    float3 position = u * u * u * p0 +
        3.0 * u * u * t * p1 +
        3.0 * u * t * t * p2 +
        t * t * t * p3;

    float3 derivative = 3.0 * u * u * (p1 - p0) +
        6.0 * u * t * (p2 - p1) +
        3.0 * t * t * (p3 - p2);
    
    float3 tangent = SafeNormalize(derivative, SafeNormalize(p3 - p0, float3(1, 0, 0)));
    
    SetAttribute(context.Attributes, ParticleAttribute_Position, float4(position, 1));
    SetAttribute(context.Attributes, ParticleAttribute_Tangent, float4(tangent, 0));
    SetAttribute(context.Attributes, ParticleAttribute_Velocity, 0.0);
}

#endif
