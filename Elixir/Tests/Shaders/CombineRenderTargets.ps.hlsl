[[vk::binding(0, 0)]]
Texture2D firstTarget : register(t0);

[[vk::binding(1, 0)]]
Texture2D secondTarget : register(t1);

float4 main() : SV_TARGET
{
    const float4 first = firstTarget.Load(int3(0, 0, 0));
    const float4 second = secondTarget.Load(int3(0, 0, 0));
    return float4(first.r, second.g / 4, second.b * first.g, 1);
}
