struct Input
{
    float4 Position : SV_Position;
    float3 World : TEXCOORD0;
    float2 UV : TEXCOORD1;
    nointerpolation uint Mode : TEXCOORD2;
    float3 Normal : TEXCOORD3;
};
float4 main(Input input) : SV_Target0
{
    float3 normal = input.Normal / max(length(input.Normal), 1e-6);
    float diffuse = 0.3 + 0.7 * abs(dot(normal, normalize(float3(0.3, 0.85, 0.4))));
    float3 color;
    if (input.Mode == 0)
        color = float3(0.1, 0.48, 0.78);
    else if (input.Mode == 1) color = float3(0.8, 0.32, 0.12);
    else
    {
        float checker = float((int(floor(input.UV.x)) + int(floor(input.UV.y))) & 1);
        color = lerp(float3(0.06, 0.075, 0.1), float3(0.11, 0.13, 0.16), checker);
    }
    return float4(color * diffuse, 1);
}
