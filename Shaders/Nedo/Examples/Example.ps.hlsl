[[vk::binding(3, 0)]] StructuredBuffer<float> faceAreas;
struct Parameters
{
    float4x4 ViewProjection;
    float4 A;
    float4 B;
    float4 Color;
    uint4 Modes;
};
[[vk::push_constant]] ConstantBuffer<Parameters> pc;
struct Input
{
    float4 Position : SV_Position;
    float3 World : TEXCOORD0;
    float3 Normal : TEXCOORD1;
    float3 Color : TEXCOORD2;
    nointerpolation uint Mode : TEXCOORD3;
    nointerpolation uint Face : TEXCOORD4;
};
float4 main(Input input) : SV_Target0
{
    if (input.Mode == 0 && pc.Modes.z != 0 && faceAreas[input.Face] <= 0)
        discard;
    float3 n = normalize(input.Normal);
    if (input.Mode == 0 && (pc.Modes.w & 2) != 0)
    {
        float3 geometric = cross(ddx(input.World), ddy(input.World));
        if (dot(geometric, geometric) > 1e-20)
            n = normalize(geometric);
    }
    float light = .28 + .72 * abs(dot(n, normalize(float3(.3, .85, .4))));
    float3 color = input.Color;
    if (input.Mode == 1 && pc.Modes.w != 0)
    {
        float3 radial = normalize(input.World - pc.A.xyz);
        float stripe = sin(atan2(radial.z, radial.x) * 8 - pc.B.w * 8);
        color = lerp(float3(.15, .28, .5), color, smoothstep(-.1, .1, stripe));
    }
    if (input.Mode == 2)
    {
        int checker = (int(floor(input.World.x * 10)) + int(floor(input.World.z * 10))) & 1;
        color = lerp(float3(.045, .06, .08), float3(.08, .1, .13), float(checker));
    }
    return float4(color * light, 1);
}
