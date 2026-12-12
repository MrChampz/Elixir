[[vk::binding(0, 0)]] StructuredBuffer<float4> positions;
[[vk::binding(1, 0)]] RWStructuredBuffer<float4> surface;
struct SurfaceParameters
{
    uint SimulationSide;
    uint RenderSide;
    uint2 Reserved;
};
[[vk::push_constant]] ConstantBuffer<SurfaceParameters> surfaceParameters;

// Tensor-product Catmull-Rom interpolation passes through the simulated vertices.
// Analytic derivatives give a continuous normal instead of a normal per triangle.
float3 Cubic(float3 a, float3 b, float3 c, float3 d, float t)
{
    return b + 0.5 * t * (c - a + t * (2 * a - 5 * b + 4 * c - d
        + t * (3 * b - a - 3 * c + d)));
}

float3 CubicDerivative(float3 a, float3 b, float3 c, float3 d, float t)
{
    return 0.5 * (c - a + t * (2 * (2 * a - 5 * b + 4 * c - d)
        + 3 * t * (3 * b - a - 3 * c + d)));
}

float3 Point(int x, int z, int side)
{
    return positions[uint(clamp(z, 0, side - 1) * side + clamp(x, 0, side - 1))].xyz;
}

void ClothSurface(float2 coordinate, int side, out float3 world, out float3 normal)
{
    int2 cell = min(int2(floor(coordinate)), side - 2);
    float2 t = coordinate - float2(cell);
    float3 rows[4];
    float3 derivatives[4];
    [unroll]
    for (int row = 0; row < 4; ++row)
    {
        int z = cell.y + row - 1;
        float3 a = Point(cell.x - 1, z, side);
        float3 b = Point(cell.x, z, side);
        float3 c = Point(cell.x + 1, z, side);
        float3 d = Point(cell.x + 2, z, side);
        rows[row] = Cubic(a, b, c, d, t.x);
        derivatives[row] = CubicDerivative(a, b, c, d, t.x);
    }
    world = Cubic(rows[0], rows[1], rows[2], rows[3], t.y);
    float3 u = Cubic(derivatives[0], derivatives[1], derivatives[2], derivatives[3], t.y);
    float3 v = CubicDerivative(rows[0], rows[1], rows[2], rows[3], t.y);
    float3 crossed = cross(u, v);
    float magnitude = length(crossed);
    normal = magnitude > 1e-10 ? crossed / magnitude : float3(0, 1, 0);
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint side = surfaceParameters.SimulationSide;
    uint renderSide = surfaceParameters.RenderSide;
    if (id.x >= renderSide * renderSide) return;
    float2 coordinate = float2(id.x % renderSide, id.x / renderSide)
        * (float(side - 1) / float(renderSide - 1));
    float3 world, normal;
    ClothSurface(coordinate, int(side), world, normal);
    surface[id.x * 2] = float4(world, 1);
    surface[id.x * 2 + 1] = float4(normal, 0);
}
