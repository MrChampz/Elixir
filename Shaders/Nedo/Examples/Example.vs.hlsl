[[vk::binding(0, 0)]] StructuredBuffer<float4> positions;
[[vk::binding(1, 0)]] StructuredBuffer<float4> normals;
[[vk::binding(2, 0)]] StructuredBuffer<float4> colors;
[[vk::binding(4, 0)]] StructuredBuffer<float4> bodies;
[[vk::binding(5, 0)]] StructuredBuffer<float4> obstacle;
[[vk::binding(6, 0)]] StructuredBuffer<uint> triangles;
struct Parameters
{
    float4x4 ViewProjection;
    float4 A;
    float4 B;
    float4 Color;
    uint4 Modes;   // draw mode, body index, tearing flag, cloth flags or sphere spin
};
[[vk::push_constant]] ConstantBuffer<Parameters> pc;
struct Output
{
    float4 Position : SV_Position;
    float3 World : TEXCOORD0;
    float3 Normal : TEXCOORD1;
    float3 Color : TEXCOORD2;
    nointerpolation uint Mode : TEXCOORD3;
    nointerpolation uint Face : TEXCOORD4;
};
static const uint corners[6] = {0, 1, 2, 2, 1, 3};
float3 rotate(float4 q, float3 p)
{
    return p + 2 * cross(q.xyz, cross(q.xyz, p) + q.w * p);
}
void sphere(uint id, out float3 normal)
{
    uint cell = id / 6, corner = corners[id % 6];
    float2 uv = float2(cell % 64 + (corner & 1), cell / 64 + (corner >> 1));
    float lon = uv.x * 6.28318530718 / 64, lat = uv.y * 3.14159265359 / 32;
    normal = float3(sin(lat) * cos(lon), cos(lat), sin(lat) * sin(lon));
}
void box(uint id, out float3 p, out float3 n)
{
    uint face = id / 6, corner = corners[id % 6];
    float2 uv = float2(corner & 1, corner >> 1) * 2 - 1;
    uint axis = face / 2;
    n = 0;
    n[axis] = (face & 1) ? 1 : -1;
    p = n;
    p[(axis + 1) % 3] = uv.x;
    p[(axis + 2) % 3] = uv.y;
}
Output main(uint id : SV_VertexID)
{
    Output o;
    uint mode = pc.Modes.x;
    float3 p = 0, n = float3(0, 1, 0), color = pc.Color.xyz;
    if (mode == 0)
    {
        // Cloth flags: bit 0 uses indexed vertices; bit 1 derives normals per pixel.
        uint v = (pc.Modes.w & 1) != 0 ? id : triangles[id];
        p = positions[v].xyz;
        n = (pc.Modes.w & 2) != 0 ? float3(0, 1, 0) : normals[v].xyz;
        color = colors[v].xyz;
    }
    else if (mode == 1)
    {
        sphere(id, n);
        p = pc.A.xyz + pc.A.w * n;
    }
    else if (mode == 2)
    {
        uint corner = corners[id % 6];
        p = float3((corner & 1) * 4.0 - 2, pc.A.x - .003, (corner >> 1) * 4.0 - 2);
    }
    else if (mode == 3)
    {
        box(id, p, n);
        p *= pc.B.xyz;
    }
    else if (mode == 4)
    {
        uint i = pc.Modes.y * 5;
        float4 data = bodies[i + 4], q = bodies[i + 2];
        if (data.w > 1.5)
        {
            box(id % 36, p, n);
            p *= data.xyz;
        }
        else
        {
            sphere(id, n);
            p = n * bodies[i + 1].w;
        }
        p = rotate(q, p) + bodies[i].xyz;
        n = rotate(q, n);
        if (data.w > 1.5 && id >= 36)
            p = bodies[i].xyz;
    }
    else if (mode == 5)
    {
        uint cell = id / 6, corner = corners[id % 6];
        uint ring = cell / 64 + (corner >> 1);
        float lon = (cell % 64 + (corner & 1)) * 6.28318530718 / 64;
        float lat = min(ring, 16u) * 3.14159265359 / 32;
        if (ring > 16)
            lat = (ring - 1) * 3.14159265359 / 32;
        float3 axis = normalize(pc.B.xyz - pc.A.xyz);
        float3 right =
            normalize(cross(axis, abs(axis.y) < .9 ? float3(0, 1, 0) : float3(1, 0, 0)));
        float3 forward = cross(right, axis);
        n = sin(lat) * (cos(lon) * right + sin(lon) * forward) + cos(lat) * axis;
        p = (ring <= 16 ? pc.B.xyz : pc.A.xyz) + pc.A.w * n;
    }
    else if (mode == 6)
    {
        p = obstacle[id * 2].xyz;
        n = obstacle[id * 2 + 1].xyz;
    }
    o.Position = mul(pc.ViewProjection, float4(p, 1));
    o.Face = id / 3;
    o.World = p;
    o.Normal = n;
    o.Color = color;
    o.Mode = mode;
    return o;
}
