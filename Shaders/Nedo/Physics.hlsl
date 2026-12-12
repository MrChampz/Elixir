// Cloth elasticity and dihedral gradients adapted from tinyNeDO, Apache-2.0.
// Vertex gathers replace atomic gradient scatter for deterministic FP32 accumulation.
#ifndef ELIXIR_NEDO_PHYSICS_HLSL
#define ELIXIR_NEDO_PHYSICS_HLSL
struct PhysicsParameters
{
    uint4 Counts; // vertices, faces, hinges, unused
    float4 Time; // dt, gravity, damping, maximum displacement per substep
    float4 Material; // shear, bulk, bending, floor height
    float4 Sphere; // center and radius
    float4 Wind; // velocity and drag coefficient
    float4 Limits; // maximum edge stretch ratio, unused
};
[[vk::push_constant]] ConstantBuffer<PhysicsParameters> pc;
[[vk::binding(0, 0)]] StructuredBuffer<float4> rest;
[[vk::binding(1, 0)]] RWStructuredBuffer<float4> positions;
[[vk::binding(2, 0)]] RWStructuredBuffer<float4> velocities;
[[vk::binding(3, 0)]] RWStructuredBuffer<float4> inertial;
[[vk::binding(4, 0)]] RWStructuredBuffer<float4> candidate;
[[vk::binding(5, 0)]] StructuredBuffer<uint4> faces;
[[vk::binding(6, 0)]] StructuredBuffer<float4> face_dm;
[[vk::binding(7, 0)]] StructuredBuffer<float> areas;
[[vk::binding(8, 0)]] StructuredBuffer<uint4> hinges;
[[vk::binding(9, 0)]] StructuredBuffer<float2> hinge_data;
[[vk::binding(10, 0)]] RWStructuredBuffer<float4> face_gradient;
[[vk::binding(11, 0)]] RWStructuredBuffer<float4> hinge_gradient;
[[vk::binding(12, 0)]] StructuredBuffer<uint> face_rows;
[[vk::binding(13, 0)]] StructuredBuffer<uint2> face_entries;
[[vk::binding(14, 0)]] StructuredBuffer<uint> hinge_rows;
[[vk::binding(15, 0)]] StructuredBuffer<uint2> hinge_entries;
[[vk::binding(16, 0)]] RWStructuredBuffer<float4> grad_in;
[[vk::binding(17, 0)]] RWStructuredBuffer<float4> last_grad;
[[vk::binding(18, 0)]] RWStructuredBuffer<float4> last_update;
[[vk::binding(19, 0)]] RWStructuredBuffer<float4> log_scale;
[[vk::binding(20, 0)]] StructuredBuffer<float4> update_out;
[[vk::binding(21, 0)]] StructuredBuffer<float> pins;
[[vk::binding(22, 0)]] StructuredBuffer<uint> csr_row_ptr;
[[vk::binding(23, 0)]] StructuredBuffer<uint> csr_neighbors;
[[vk::binding(24, 0)]] StructuredBuffer<uint2> stretch_edges;
[[vk::binding(25, 0)]] StructuredBuffer<float4> tethers;

float LocalDisplacementLimit(uint i)
{
    float limit = pc.Time.w;
    for (uint e = csr_row_ptr[i]; e < csr_row_ptr[i + 1]; ++e)
    {
        uint j = csr_neighbors[e];
        if (j != i)
            limit = min(limit, 0.25 * length(rest[j].xyz - rest[i].xyz));
    }
    return limit;
}

float3 Project(float3 value)
{
    value.y = max(value.y, pc.Material.w);
    if (pc.Sphere.w > 0)
    {
        float3 offset = value - pc.Sphere.xyz;
        float distance = length(offset);
        if (distance < pc.Sphere.w)
            value = pc.Sphere.xyz + (distance > 1e-8 ? offset / distance : float3(0, 1, 0))
                * pc.Sphere.w;
    }
    value.y = max(value.y, pc.Material.w);
    return value;
}

float3 Constrain(uint i, float3 value)
{
    float4 tether = tethers[i];
    if (tether.w >= 0)
    {
        float3 offset = value - tether.xyz;
        float distance = length(offset);
        float maximum = tether.w * pc.Limits.x;
        if (distance > maximum) value = tether.xyz + offset * (maximum / distance);
    }
    return Project(value);
}

void Reset(uint i)
{
    if (i >= pc.Counts.x) return;
    positions[i] = rest[i];
    velocities[i] = float4(0, 0, 0, pins[i]);
    candidate[i] = float4(rest[i].xyz, pins[i]);
    last_grad[i] = last_update[i] = 0;
    if (i == 0) log_scale[0] = log_scale[1] = float4(-9.21034037, -9.21034037, -9.21034037, 0);
}

void Prepare(uint i)
{
    if (i >= pc.Counts.x) return;
    float3 prediction = positions[i].xyz + pc.Time.x * exp(-pc.Time.z * pc.Time.x)
        * velocities[i].xyz;
    inertial[i] = float4(prediction, positions[i].w);
    prediction.y -= pc.Time.y * pc.Time.x * pc.Time.x;
    float3 displacement = prediction - positions[i].xyz;
    float distance = length(displacement);
    float limit = LocalDisplacementLimit(i);
    if (distance > limit) displacement *= limit / distance;
    candidate[i] = float4(pins[i] > 0.5 ? rest[i].xyz
        : Constrain(i, positions[i].xyz + displacement), pins[i]);
}

float3 NormalDerivative(float3 normal, float magnitude, float3 gradient)
{
    return (gradient - normal * dot(normal, gradient)) / magnitude;
}

void ClothGradient(uint i)
{
    if (i < pc.Counts.y)
    {
        uint3 f = faces[i].xyz;
        float3 a = candidate[f.y].xyz - candidate[f.x].xyz;
        float3 b = candidate[f.z].xyz - candidate[f.x].xyz;
        float4 dm = face_dm[i];
        float3 f0 = a * dm.x + b * dm.y;
        float3 f1 = a * dm.z + b * dm.w;
        float3 cr = cross(f0, f1);
        float ratio = sqrt(max(dot(cr, cr), 1e-20));
        float derivative = (pc.Material.y * (ratio - 1) - pc.Material.x) / ratio;
        float3 p0 = areas[i] * (pc.Material.x * f0 + derivative * cross(f1, cr));
        float3 p1 = areas[i] * (pc.Material.x * f1 + derivative * cross(cr, f0));
        float3 g1 = p0 * dm.x + p1 * dm.z;
        float3 g2 = p0 * dm.y + p1 * dm.w;
        float3 normal = cross(a, b);
        float magnitude = length(normal);
        float3 windGradient = 0;
        if (magnitude > 1e-8)
        {
            normal /= magnitude;
            float3 relative = pc.Wind.xyz - (velocities[f.x].xyz + velocities[f.y].xyz
                + velocities[f.z].xyz) / 3;
            float speed = length(relative);
            if (speed > 25) relative *= 25 / speed;
            float vn = dot(relative, normal);
            windGradient = -pc.Wind.w * magnitude * abs(vn) * vn * normal / 6;
        }
        face_gradient[i * 3] = float4(-g1 - g2 + windGradient, 0);
        face_gradient[i * 3 + 1] = float4(g1 + windGradient, 0);
        face_gradient[i * 3 + 2] = float4(g2 + windGradient, 0);
    }
    if (i < pc.Counts.z)
    {
        uint4 h = hinges[i];
        float3 a = candidate[h.z].xyz - candidate[h.x].xyz;
        float3 b = candidate[h.w].xyz - candidate[h.x].xyz;
        float3 c = candidate[h.w].xyz - candidate[h.y].xyz;
        float3 d = candidate[h.z].xyz - candidate[h.y].xyz;
        float3 first = cross(a, b), second = cross(c, d), edge = candidate[h.w].xyz - candidate[h.z].xyz;
        float al = length(first), bl = length(second), el = length(edge);
        float3 gx = 0, gy = 0, gz = 0, gw = 0;
        if (al > 1e-10 && bl > 1e-10 && el > 1e-8)
        {
            float3 n1 = first / al, n2 = second / bl, tangent = edge / el;
            float3 cr = cross(n1, n2);
            float ca = dot(n1, n2), sa = dot(tangent, cr);
            float delta = atan2(sa, ca) - hinge_data[i].y;
            delta = atan2(sin(delta), cos(delta));
            float scale = pc.Material.z * hinge_data[i].x * delta / max(ca * ca + sa * sa, 1e-12);
            float dc = -sa * scale, ds = ca * scale;
            float3 g1 = NormalDerivative(n1, al, dc * n2 + ds * cross(n2, tangent));
            float3 g2 = NormalDerivative(n2, bl, dc * n1 + ds * cross(tangent, n1));
            float3 ge = NormalDerivative(tangent, el, ds * cr);
            float3 ga = cross(b, g1), gb = cross(g1, a), gc = cross(d, g2), gd = cross(g2, c);
            gx = -ga - gb; gy = -gc - gd; gz = ga + gd - ge; gw = gb + gc + ge;
        }
        hinge_gradient[i * 4] = float4(gx, 0);
        hinge_gradient[i * 4 + 1] = float4(gy, 0);
        hinge_gradient[i * 4 + 2] = float4(gz, 0);
        hinge_gradient[i * 4 + 3] = float4(gw, 0);
    }
}

void Gather(uint i)
{
    if (i >= pc.Counts.x) return;
    float mass = positions[i].w;
    float3 gradient = mass * (candidate[i].xyz - inertial[i].xyz) / (pc.Time.x * pc.Time.x);
    gradient.y += mass * pc.Time.y;
    for (uint e = face_rows[i]; e < face_rows[i + 1]; ++e)
    {
        uint2 entry = face_entries[e];
        gradient += face_gradient[entry.x * 3 + entry.y].xyz;
    }
    for (uint e = hinge_rows[i]; e < hinge_rows[i + 1]; ++e)
    {
        uint2 entry = hinge_entries[e];
        gradient += hinge_gradient[entry.x * 4 + entry.y].xyz;
    }
    grad_in[i] = float4(pins[i] > 0.5 ? float3(0, 0, 0) : gradient, pins[i]);
}

void Accept(uint i)
{
    if (i >= pc.Counts.x) return;
    float3 current = candidate[i].xyz;
    float3 delta = update_out[i].xyz;
    if (!all(isfinite(delta))) delta = 0;
    float3 offset = current + delta - positions[i].xyz;
    float magnitude = length(offset);
    float limit = LocalDisplacementLimit(i);
    if (magnitude > limit) offset *= limit / magnitude;
    float3 next = pins[i] > 0.5 ? rest[i].xyz : Constrain(i, positions[i].xyz + offset);
    candidate[i] = float4(next, pins[i]);
    last_grad[i] = grad_in[i];
    last_update[i] = float4(next - current, 0);
    if (i == 0) log_scale[0] = log_scale[1];
}

// A batch contains independent edges. Dispatch barriers separate batches so no
// invocation reads or writes a vertex concurrently with a neighboring constraint.
void Stretch(uint i)
{
    if (i >= pc.Counts.x) return;
    uint2 edge = stretch_edges[pc.Counts.w + i];
    float3 first = candidate[edge.x].xyz;
    float3 second = candidate[edge.y].xyz;
    float3 direction = second - first;
    float distance = length(direction);
    float maximum = pc.Limits.x * length(rest[edge.y].xyz - rest[edge.x].xyz);
    float massScale = max(rest[edge.x].w, rest[edge.y].w);
    float firstWeight = pins[edge.x] > 0.5 ? 0 : rest[edge.y].w / massScale;
    float secondWeight = pins[edge.y] > 0.5 ? 0 : rest[edge.x].w / massScale;
    float weight = firstWeight + secondWeight;
    if (distance > maximum && weight > 0)
    {
        float3 correction = (1 - maximum / distance) * direction / weight;
        float3 nextFirst = firstWeight > 0 ? Constrain(edge.x, first + firstWeight * correction) : first;
        float3 nextSecond = secondWeight > 0 ? Constrain(edge.y, second - secondWeight * correction) : second;
        candidate[edge.x] = float4(nextFirst, pins[edge.x]);
        candidate[edge.y] = float4(nextSecond, pins[edge.y]);
        last_update[edge.x] += float4(nextFirst - first, 0);
        last_update[edge.y] += float4(nextSecond - second, 0);
    }
}

void Finish(uint i)
{
    if (i >= pc.Counts.x) return;
    velocities[i] = float4((candidate[i].xyz - positions[i].xyz) / pc.Time.x, pins[i]);
    positions[i] = float4(candidate[i].xyz, positions[i].w);
}
#endif
