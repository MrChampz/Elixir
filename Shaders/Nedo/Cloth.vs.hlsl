[[vk::binding(0, 0)]] StructuredBuffer<float4> surface;
struct ViewParameters
{
    float4x4 ViewProjection;
    float4 Sphere;
    float4 Options; // floor, draw mode, simulation grid side, render grid side
};
[[vk::push_constant]] ConstantBuffer<ViewParameters> pc;
struct Output
{
    float4 Position : SV_Position;
    float3 World : TEXCOORD0;
    float2 UV : TEXCOORD1;
    nointerpolation uint Mode : TEXCOORD2;
    float3 Normal : TEXCOORD3;
};
Output main(uint id : SV_VertexID)
{
    Output output;
    uint mode = uint(pc.Options.y);
    float3 world;
    float2 uv;
    float3 normal;
    static const uint corners[6] = {0, 1, 2, 2, 1, 3};
    if (mode == 0)
    {
        world = surface[id * 2].xyz;
        normal = surface[id * 2 + 1].xyz;
        uv = 0;
    }
    else if (mode == 1)
    {
        uint cell = id / 6;
        uint corner = corners[id % 6];
        uv = float2(float(cell % 32 + (corner & 1)) / 32,
            float(cell / 32 + (corner >> 1)) / 16);
        float longitude = uv.x * 6.28318530718;
        float latitude = uv.y * 3.14159265359;
        normal = float3(sin(latitude) * cos(longitude),
            cos(latitude), sin(latitude) * sin(longitude));
        world = pc.Sphere.xyz + pc.Sphere.w * normal;
    }
    else
    {
        uint corner = corners[id % 6];
        uv = float2(corner & 1, corner >> 1) * 8 - 4;
        world = float3(uv.x, pc.Options.x - 0.005, uv.y);
        normal = float3(0, 1, 0);
    }
    output.Position = mul(pc.ViewProjection, float4(world, 1));
    output.World = world;
    output.UV = uv;
    output.Mode = mode;
    output.Normal = normal;
    return output;
}
