// Ported from tinyNeDO f75915d6b3a58e9aceff3924bcd55795c2e20c84, Apache-2.0.
struct Params
{
    uint4 Size;
    float4 Physics;
    float Time, Wind, LogScale;
    uint Is3D;
    float4 Obstacle;
    float4 Brush;
    float4 Impulse;
    float4 Resolution;
};
[[vk::binding(0, 0)]] ConstantBuffer<Params> sp;
[[vk::binding(1, 0)]] RWStructuredBuffer<uint> flags;
[[vk::binding(2, 0)]] RWStructuredBuffer<float4> velA;
[[vk::binding(3, 0)]] RWStructuredBuffer<float4> velB;
[[vk::binding(4, 0)]] RWStructuredBuffer<float4> fieldA;
[[vk::binding(5, 0)]] RWStructuredBuffer<float4> fieldB;
[[vk::binding(6, 0)]] RWStructuredBuffer<float4> vort;
[[vk::binding(7, 0)]] RWStructuredBuffer<float> pressure;
[[vk::binding(8, 0)]] RWStructuredBuffer<float> rhs;
[[vk::binding(9, 0)]] RWStructuredBuffer<float4> grad_in;
[[vk::binding(10, 0)]] RWStructuredBuffer<float4> raw_grad;
[[vk::binding(11, 0)]] RWStructuredBuffer<float4> last_grad;
[[vk::binding(12, 0)]] RWStructuredBuffer<float4> last_update;
[[vk::binding(13, 0)]] RWStructuredBuffer<float4> update_out;
[[vk::binding(14, 0)]] RWStructuredBuffer<float4> log_scale;
uint idx(uint3 c)
{
    return (c.z * sp.Size.y + c.y) * sp.Size.x + c.x;
}
uint3 coord(uint i)
{
    return uint3(i % sp.Size.x, (i / sp.Size.x) % sp.Size.y, i / (sp.Size.x * sp.Size.y));
}
float4 sampleA(float3 p, bool field)
{
    p = clamp(p, .5, max(float3(sp.Size.xyz) - 1.5, .5));
    uint3 a = uint3(floor(p)), b = min(a + 1, sp.Size.xyz - 1);
    if (!sp.Is3D)
        a.z = b.z = 0;
    float3 f = p - floor(p);
    float4 value = 0;
    [unroll] for (uint z = 0; z < 2; ++z)[unroll] for (uint y = 0; y < 2;
                                                       ++y)[unroll] for (uint x = 0; x < 2;
                                                                         ++x)
    {
        uint i = idx(uint3(x ? b.x : a.x, y ? b.y : a.y, z ? b.z : a.z));
        float w = (x ? f.x : 1 - f.x) * (y ? f.y : 1 - f.y) * (z ? f.z : 1 - f.z);
        value += (field ? fieldA[i] : velA[i]) * w;
    }
    return value;
}
void masks(uint3 id)
{
    uint i = id.x;
    if (i >= sp.Size.w)
        return;
    uint3 c = coord(i);
    bool side =
        c.x == 0 || c.x + 1 == sp.Size.x || (sp.Is3D && (c.z == 0 || c.z + 1 == sp.Size.z));
    uint flag = 1;
    if (c.y + 1 == sp.Size.y && !side)
        flag = 2;
    else if (side || c.y == 0 || c.y + 1 == sp.Size.y)
        flag = 0;
    float3 p = (float3(c) + .5) / float3(sp.Size.xyz);
    if (!sp.Is3D)
        p.z = .5;
    if (length(p - sp.Obstacle.xyz) < sp.Obstacle.w)
        flag = 0;
    flags[i] = flag;
}
void advect(uint3 id)
{
    uint i = id.x;
    if (i >= sp.Size.w)
        return;
    if (flags[i] != 1)
    {
        velB[i] = 0;
        fieldB[i] = 0;
        return;
    }
    uint3 c = coord(i);
    float dt = sp.Physics.x;
    float3 pos = float3(c), mid = pos - .5 * dt * velA[i].xyz;
    float3 src = pos - dt * sampleA(mid, false).xyz;
    float3 v = sampleA(src, false).xyz;
    float2 fld = sampleA(src, true).xy * float2(sp.Physics.w, sp.Physics.w * .985);
    float3 p = (float3(c) + .5) / float3(sp.Size.xyz);
    if (!sp.Is3D)
        p.z = .5;
    float3 emit = float3(
        .5 + .055 * sin(sp.Time * 1.45) + .025 * cos(sp.Time * 3.1), sp.Is3D ? .10 : .11,
        sp.Is3D ? .5 + .05 * cos(sp.Time * 1.25) : .5
    );
    float radius = sp.Is3D ? .064 : .052;
    float g = exp(-dot(p - emit, p - emit) / (2 * radius * radius));
    if (g > .01)
    {
        fld =
            min(sp.Is3D ? float2(1.55, 1.65) : float2(2.2, 2),
                fld + g * (sp.Is3D ? float2(.28, .38) : float2(.42, .52)));
        v.y += g * (sp.Is3D ? .92 : 1.45) * sp.Resolution.x;
        v.x += g * (sp.Is3D ? .24 : .16) * cos(sp.Time * 2.7 + p.y * 8) * sp.Resolution.x;
        if (sp.Is3D)
            v.z += g * .22 * sin(sp.Time * 2.3 + p.x * 8) * sp.Resolution.x;
    }
    if (sp.Brush.w > .5)
    {
        float3 d = p - sp.Brush.xyz;
        float r = max(sp.Impulse.w, .025);
        float gb = exp(-dot(d, d) / (2 * r * r));
        if (gb > .005)
        {
            fld = min(float2(2.4, 2.2), fld + gb * float2(.65, .75));
            v += gb * sp.Impulse.xyz * sp.Resolution.x;
        }
    }
    v.y += dt * (sp.Physics.y * fld.y - .08 * fld.x) * sp.Resolution.x;
    v.x += dt * sp.Wind * .18 * sp.Resolution.x;
    if (!sp.Is3D)
        v.z = 0;
    float speed = length(v), cap = (sp.Is3D ? 2.2 : 3.5) * sp.Resolution.x;
    if (speed > cap)
        v *= cap / speed;
    velB[i] = float4(v, 0);
    fieldB[i] = float4(fld, 0, 0);
}
void vorticity(uint3 id)
{
    uint i = id.x;
    if (i >= sp.Size.w)
        return;
    if (flags[i] != 1)
    {
        vort[i] = 0;
        return;
    }
    uint3 c = coord(i);
    float3 l = velB[idx(c - uint3(1, 0, 0))].xyz, r = velB[idx(c + uint3(1, 0, 0))].xyz;
    float3 d = velB[idx(c - uint3(0, 1, 0))].xyz, u = velB[idx(c + uint3(0, 1, 0))].xyz;
    float3 w = float3(0, 0, .5 * ((r.y - l.y) - (u.x - d.x)));
    if (sp.Is3D)
    {
        float3 b = velB[idx(c - uint3(0, 0, 1))].xyz, f = velB[idx(c + uint3(0, 0, 1))].xyz;
        w.x = .5 * ((u.z - d.z) - (f.y - b.y));
        w.y = .5 * ((f.x - b.x) - (r.z - l.z));
    }
    vort[i] = float4(w, length(w));
}
void confine(uint3 id)
{
    uint i = id.x;
    if (i >= sp.Size.w)
        return;
    if (flags[i] != 1)
    {
        velA[i] = 0;
        return;
    }
    uint3 c = coord(i);
    float3 g = float3(
                   vort[idx(c + uint3(1, 0, 0))].w - vort[idx(c - uint3(1, 0, 0))].w,
                   vort[idx(c + uint3(0, 1, 0))].w - vort[idx(c - uint3(0, 1, 0))].w, 0
               ) *
               .5;
    if (sp.Is3D)
        g.z = .5 * (vort[idx(c + uint3(0, 0, 1))].w - vort[idx(c - uint3(0, 0, 1))].w);
    float3 v = velB[i].xyz;
    if (length(g) > 1e-5)
        v += sp.Physics.x * sp.Physics.z * cross(normalize(g), vort[i].xyz);
    if (!sp.Is3D)
        v.z = 0;
    velA[i] = float4(v, 0);
}
void divergence(uint3 id)
{
    uint i = id.x;
    if (i >= sp.Size.w)
        return;
    pressure[i] = 0;
    last_grad[i] = 0;
    last_update[i] = 0;
    if (i == 0)
    {
        log_scale[0] = float4(sp.LogScale.xxx, 0);
        log_scale[1] = log_scale[0];
    }
    if (flags[i] != 1)
    {
        rhs[i] = 0;
        return;
    }
    uint3 c = coord(i);
    float div = .5 * (velA[idx(c + uint3(1, 0, 0))].x - velA[idx(c - uint3(1, 0, 0))].x +
                      velA[idx(c + uint3(0, 1, 0))].y - velA[idx(c - uint3(0, 1, 0))].y);
    if (sp.Is3D)
        div += .5 * (velA[idx(c + uint3(0, 0, 1))].z - velA[idx(c - uint3(0, 0, 1))].z);
    rhs[i] = -div;
}
void poisson(uint3 id)
{
    uint i = id.x;
    if (i >= sp.Size.w)
        return;
    if (flags[i] != 1)
    {
        grad_in[i] = float4(0, 0, 0, 1);
        return;
    }
    uint3 c = coord(i);
    float diag = 0, sum = 0;
    uint ns[6] = {
        i - 1,
        i + 1,
        i - sp.Size.x,
        i + sp.Size.x,
        i - sp.Size.x * sp.Size.y,
        i + sp.Size.x * sp.Size.y
    };
    for (uint k = 0; k < (sp.Is3D ? 6u : 4u); ++k)
    {
        uint j = ns[k];
        if (flags[j] != 0)
        {
            diag += 1;
            if (flags[j] == 1)
                sum += pressure[j];
        }
    }
    float r = diag * pressure[i] - sum - rhs[i];
    grad_in[i] = float4(r, r, r, 0);
}
void apply(uint3 id)
{
    uint i = id.x;
    if (i >= sp.Size.w)
        return;
    if (i == 0)
        log_scale[0] = log_scale[1];
    if (flags[i] != 1)
    {
        pressure[i] = 0;
        last_grad[i] = float4(0, 0, 0, 1);
        last_update[i] = 0;
        return;
    }
    float3 u = update_out[i].xyz;
    float dp = (u.x + u.y + u.z) / 3;
    pressure[i] = clamp(pressure[i] + dp, -200, 200);
    last_grad[i] = raw_grad[i];
    last_update[i] = float4(dp, dp, dp, 0);
}
void project(uint3 id)
{
    uint i = id.x;
    if (i >= sp.Size.w)
        return;
    if (flags[i] != 1)
    {
        velB[i] = 0;
        return;
    }
    float ns[6];
    uint js[6] = {
        i - 1,
        i + 1,
        i - sp.Size.x,
        i + sp.Size.x,
        i - sp.Size.x * sp.Size.y,
        i + sp.Size.x * sp.Size.y
    };
    for (uint k = 0; k < (sp.Is3D ? 6u : 4u); ++k)
    {
        uint j = js[k];
        ns[k] = flags[j] == 0 ? pressure[i] : (flags[j] == 1 ? pressure[j] : 0);
    }
    float3 v =
        velA[i].xyz - float3(ns[1] - ns[0], ns[3] - ns[2], sp.Is3D ? ns[5] - ns[4] : 0) * .5;
    velB[i] = float4(v, 0);
}
void commit(uint3 id)
{
    uint i = id.x;
    if (i >= sp.Size.w)
        return;
    velA[i] = velB[i];
    fieldA[i] = fieldB[i];
}
void reset(uint3 id)
{
    uint i = id.x;
    if (i >= sp.Size.w)
        return;
    velA[i] = 0;
    velB[i] = 0;
    fieldA[i] = 0;
    fieldB[i] = 0;
    vort[i] = 0;
    pressure[i] = 0;
    rhs[i] = 0;
}
