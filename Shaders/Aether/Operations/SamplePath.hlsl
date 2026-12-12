#ifndef AETHER_OPERATION_SAMPLEPATH_HLSL
#define AETHER_OPERATION_SAMPLEPATH_HLSL

static const uint Operation_SamplePath = 16u;
static const uint SamplePath_Start = 0u;
static const uint SamplePath_ControlA = 1u;
static const uint SamplePath_ControlB = 2u;
static const uint SamplePath_End = 3u;
static const uint SamplePath_Interval = 4u;
static const uint SamplePath_Phase = 5u;
static const uint SamplePath_Sample = 6u;
static const uint SamplePath_Distances = 7u;

// Scaling first keeps normalization independent of the path's coordinate magnitude.
float3 NormalizePathDirection(float3 value, float3 fallback)
{
    float scale = max(abs(value.x), max(abs(value.y), abs(value.z)));
    if (scale == 0.0) return fallback;
    
    float3 scaled = value / scale;
    return scaled * rsqrt(dot(scaled, scaled));
}

// Distance at t = (index + 1) / 32; the distance at t = 0 is implicit.
float PathDistance(SOperandResolver resolver, uint index)
{
    return resolver.ReadValue(SamplePath_Distances + index / 4u)[index % 4u];
}

void SamplePath(
    inout SOperationExecutor executor,
    SOperandResolver resolver,
    inout SOperationExecutorContext context
)
{
    float2 interval = resolver.ReadValue(SamplePath_Interval).xy;
    float phase = resolver.ReadScalar(SamplePath_Phase);
    uint sample = resolver.ReadUInt(SamplePath_Sample);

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

    float3 p0 = resolver.ReadVector3(SamplePath_Start);
    float3 p1 = resolver.ReadVector3(SamplePath_ControlA);
    float3 p2 = resolver.ReadVector3(SamplePath_ControlB);
    float3 p3 = resolver.ReadVector3(SamplePath_End);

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
        
        float3 chord = NormalizePathDirection(p3 - p0, float3(1, 0, 0));
        float3 tangent = NormalizePathDirection(derivative, chord);
        value = float4(tangent, 0);

        if (resolver.Operation.Target == ParticleAttribute_Position)
            value.w = context.Attributes.Position.w;
    }

    SetAttribute(context.Attributes, resolver.Operation.Target, value);
}

#endif
