struct Input
{
    float4 Position : SV_Position;
    float3 World : TEXCOORD0;
    float2 UV : TEXCOORD1;
    nointerpolation uint Mode : TEXCOORD2;
};
float4 main(Input input) : SV_Target0
{
    float3 normal = normalize(cross(ddx(input.World), ddy(input.World)));
    float diffuse = 0.3 + 0.7 * abs(dot(normal, normalize(float3(0.3, 0.85, 0.4))));
    float3 color;
    if (input.Mode == 0)
    {
        float checker = float((int(floor(input.UV.x * 8)) + int(floor(input.UV.y * 8))) & 1);
        color = lerp(float3(0.07, 0.35, 0.7), float3(0.18, 0.7, 0.9), checker);
    }
    else if (input.Mode == 1) color = float3(0.8, 0.32, 0.12);
    else
    {
        float checker = float((int(floor(input.UV.x)) + int(floor(input.UV.y))) & 1);
        color = lerp(float3(0.06, 0.075, 0.1), float3(0.11, 0.13, 0.16), checker);
    }
    return float4(color * diffuse, 1);
}
