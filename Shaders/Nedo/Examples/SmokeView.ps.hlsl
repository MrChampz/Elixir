// Ported from tinyNeDO f75915d6b3a58e9aceff3924bcd55795c2e20c84, Apache-2.0.
[[vk::binding(0, 0)]] StructuredBuffer<float4> fields;
[[vk::binding(1, 0)]] StructuredBuffer<float4> velocity;
struct Params
{
    float4 Eye, Right, Up, Forward, Obstacle;
    uint4 Grid;
};
[[vk::push_constant]] ConstantBuffer<Params> pc;
struct Input
{
    float4 Position : SV_Position;
    float2 UV : TEXCOORD0;
};
uint idx(uint3 c)
{
    return (c.z * pc.Grid.y + c.y) * pc.Grid.x + c.x;
}
float2 sampleField(float3 uv)
{
    float3 p = clamp(uv * pc.Grid.xyz - .5, 0, float3(pc.Grid.xyz) - 1.001);
    p.z = max(p.z, 0);
    uint3 a = uint3(floor(p)), b = min(a + 1, pc.Grid.xyz - 1);
    float3 f = frac(p);
    float2 sum = 0;
    [unroll] for (uint z = 0; z < 2; ++z)[unroll] for (uint y = 0; y < 2;
                                                       ++y)[unroll] for (uint x = 0; x < 2;
                                                                         ++x)
    {
        uint3 c = uint3(x ? b.x : a.x, y ? b.y : a.y, z ? b.z : a.z);
        sum += fields[idx(c)].xy * (x ? f.x : 1 - f.x) * (y ? f.y : 1 - f.y) *
               (z ? f.z : 1 - f.z);
    }
    return sum;
}
float sphereHit(float3 ro, float3 rd, float3 center, float radius)
{
    float3 oc = ro - center;
    float b = dot(oc, rd), c = dot(oc, oc) - radius * radius, h = b * b - c;
    if (h < 0)
        return -1;
    float t = -b - sqrt(h);
    return t > .001 ? t : -1;
}
float4 main(Input input) : SV_Target0
{
    // The Editor applies its shared HDR tone mapper after this linear-light pass.
    float2 ndc = input.UV * 2 - 1;
    ndc.y = -ndc.y;
    float3 light = normalize(float3(.62, .84, .44));
    if (pc.Grid.w == 0)
    {
        float2 dom = float2(ndc.x * pc.Eye.w, ndc.y) / .88 * .5 + .5;
        float3 bg =
            lerp(float3(.032, .038, .052), float3(.016, .019, .026), length(ndc) * .55);
        float outside = max(max(-dom.x, dom.x - 1), max(-dom.y, dom.y - 1));
        if (outside > .004)
            return float4(bg, 1);
        if (outside > 0)
            return float4(.24, .30, .40, 1);
        float2 fld = max(sampleField(float3(dom, 0)), 0);
        float e = 1.0 / pc.Grid.x;
        float dx = sampleField(float3(dom + float2(e, 0), 0)).x -
                   sampleField(float3(dom - float2(e, 0), 0)).x;
        float dy = sampleField(float3(dom + float2(0, e), 0)).x -
                   sampleField(float3(dom - float2(0, e), 0)).x;
        float3 n = normalize(float3(-dx * 2.8, -dy * 2.8, .42));
        float ndl = saturate(dot(n, normalize(float3(.45, .75, .55))) * .5 + .5);
        float3 plume = lerp(float3(.08, .13, .22), float3(.76, .87, .98), pow(ndl, 1.15));
        uint2 cell = min(uint2(saturate(dom) * pc.Grid.xy), pc.Grid.xy - 1);
        float2 vel = velocity[idx(uint3(cell, 0))].xy;
        plume += float3(.06, .10, .16) * min(length(vel) * .25, .4);
        float3 ember = float3(1.45, .48, .12) * pow(clamp(fld.y * .85, 0, 1.4), 1.65) +
                       float3(1.8, 1.25, .65) * pow(clamp(fld.y * .65, 0, 1.2), 3.2);
        float alpha = 1 - exp(-fld.x * 2.1);
        float3 col = lerp(bg * 1.15, plume, alpha) + ember * (.55 + .45 * alpha);
        float2 d = dom - pc.Obstacle.xy;
        float r = pc.Obstacle.w;
        if (length(d) < r)
        {
            float3 no = float3(d / r, sqrt(max(1 - dot(d / r, d / r), 0)));
            float diff = max(dot(no, light), 0),
                  spec = pow(max(dot(no, normalize(light + float3(0, 0, 1))), 0), 36);
            col = float3(.11, .14, .19) * (.45 + .85 * diff) +
                  float3(.55, .72, .95) * (.28 * pow(1 - no.z, 2.5) + .45 * spec);
        }
        return float4(col, 1);
    }
    float3 ro = pc.Eye.xyz;
    float3 rd = normalize(
        pc.Forward.xyz + pc.Right.xyz * (ndc.x * pc.Eye.w * pc.Right.w) +
        pc.Up.xyz * (ndc.y * pc.Right.w)
    );
    float3 bg =
        lerp(float3(.022, .027, .038), float3(.055, .072, .105), saturate(rd.y * .5 + .5));
    float stop = 1e6;
    if (rd.y < -.0005)
    {
        float t = -ro.y / rd.y;
        if (t > 0)
        {
            stop = t;
            float3 fp = ro + rd * t;
            float r2 = dot(fp.xz, fp.xz);
            float2 grid = abs(frac(fp.xz * 4 - .5) - .5) / .035;
            float gridLine = 1 - min(min(grid.x, grid.y), 1);
            bg = lerp(
                bg,
                float3(.042, .05, .066) + float3(.06, .085, .12) * gridLine * .5 +
                    exp(-r2 * 6.5) * float3(.24, .11, .04),
                exp(-r2 * .28)
            );
        }
    }
    float3 center = pc.Obstacle.xyz - float3(.5, 0, .5);
    float hitSphere = sphereHit(ro, rd, center, pc.Obstacle.w);
    if (hitSphere > 0 && hitSphere < stop)
    {
        stop = hitSphere;
        float3 n = normalize(ro + rd * stop - center);
        float diff = max(dot(n, light), 0),
              spec = pow(max(dot(n, normalize(light - rd)), 0), 40);
        float fres = pow(1 - max(dot(n, -rd), 0), 3);
        bg = float3(.11, .14, .19) * (.35 + .85 * diff) +
             float3(.52, .68, .92) * (.28 * fres + .42 * spec) +
             max(-n.y, 0) * float3(.36, .16, .06);
    }
    float3 safeDir = rd;
    for (uint a = 0; a < 3; ++a)
        if (abs(safeDir[a]) < 1e-6)
            safeDir[a] = 1e-6;
    float3 t0 = (float3(-.5, 0, -.5) - ro) / safeDir, t1 = (float3(.5, 1, .5) - ro) / safeDir;
    float3 low = min(t0, t1), high = max(t0, t1);
    float enter = max(max(max(low.x, low.y), low.z), 0),
          exit = min(min(min(high.x, high.y), high.z), stop);
    float3 accum = 0;
    float trans = 1;
    if (exit > enter)
    {
        uint samples = max(44u, pc.Grid.x * 4u / 3u);
        float ds = (exit - enter) / samples;
        float jitter = frac(sin(dot(input.Position.xy, float2(127.1, 311.7))) * 43758.5453123);
        float phase = .65 + .5 * pow(saturate(dot(rd, light) * .5 + .5), 2.5);
        for (uint s = 0; s < samples; ++s)
        {
            if (trans < .02)
                break;
            float3 wp = ro + rd * (enter + (s + jitter) * ds), uv = wp + float3(.5, 0, .5);
            float2 fld = sampleField(uv);
            float dens = max(fld.x - .04, 0), temp = max(fld.y - .18, 0);
            if (dens > .015 || temp > .04)
            {
                float shadow = 0;
                for (uint k = 1; k <= 3; ++k)
                {
                    float3 p = uv + light * (k * .095);
                    if (any(p < 0) || any(p > 1))
                        break;
                    shadow += max(sampleField(p).x - .04, 0) * .095;
                }
                float lt = exp(-shadow * 5.4 * 1.9), alpha = 1 - exp(-dens * 5.4 * ds);
                float3 scatter = (float3(1.35, 1.24, 1.12) * phase * lt +
                                  float3(.1, .16, .28) * (.35 + .65 * uv.y)) *
                                 float3(.84, .9, .98);
                float3 emit = float3(2.8, .72, .12) * pow(clamp(temp * .85, 0, 1.5), 2.1) +
                              float3(3, 1.95, .85) * pow(clamp(temp * .6, 0, 1.2), 3.6);
                accum += trans * (scatter * alpha + emit * ds * 2.1);
                trans *= 1 - alpha;
            }
        }
    }
    return float4(accum + trans * bg, 1);
}
