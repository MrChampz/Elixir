// Collision-aware refinement uses the same frame-slot collider uniforms as the solver.
struct ContactParameters
{
    uint Vertices, Faces;
    float Dt, Gamma, SafeRadius, SphereRadius, Floor;
    uint Capsules;
    float4 Sphere, Box, BoxHalf, BoxRotation0, BoxRotation1, BoxRotation2;
};
struct Capsule
{
    float4 Start, End, Velocity;
};
struct CapsuleParameters
{
    uint4 Count;
    Capsule Items[32];
};
[[vk::binding(4, 0)]] ConstantBuffer<ContactParameters> dat;
[[vk::binding(5, 0)]] ConstantBuffer<CapsuleParameters> cap_set;
[[vk::binding(6, 0)]] StructuredBuffer<float4> RigidBodyBuf;
float3 Rotate(float4 q, float3 p)
{
    return p + 2 * cross(q.xyz, cross(q.xyz, p) + q.w * p);
}
float3 ProjectSphere(float3 p, float3 center, float radius, float skin)
{
    float3 rel = p - center;
    float distance = length(rel);
    if (distance < radius + skin)
        p = center + (distance > 1e-6 ? rel / distance : float3(0, 1, 0)) * (radius + skin);
    return p;
}
float3 ProjectBox(float3 p, float3 half, float skin, float transition)
{
    float3 q = abs(p) - half;
    float3 outside = max(q, 0);
    float distance = length(outside) + min(max(q.x, max(q.y, q.z)), 0);
    float3 normal = 0;
    float3 direction = float3(p.x >= 0 ? 1 : -1, p.y >= 0 ? 1 : -1, p.z >= 0 ? 1 : -1);
    if (length(outside) > 1e-6)
        normal = normalize(outside) * direction;
    else if (q.x >= q.y && q.x >= q.z)
        normal.x = direction.x;
    else if (q.y >= q.z)
        normal.y = direction.y;
    else
        normal.z = direction.z;
    float offset = skin - distance;
    float correction = max(offset, 0);
    // A final C1 transition avoids a sharp ridge where the contact correction ends.
    if (transition > 0 && abs(offset) < transition)
        correction = (offset + transition) * (offset + transition) / (4 * transition);
    return p + normal * correction;
}
float3 ProjectSurface(float3 p, uint bodies, float skin, float bodySkin, float transition)
{
    p.y = max(p.y, dat.Floor + skin);
    if (dat.SphereRadius > 0)
        p = ProjectSphere(p, dat.Sphere.xyz, dat.SphereRadius, skin);
    if (dat.Box.w > .5)
    {
        float3 rel = p - dat.Box.xyz;
        float3 local = float3(
            dot(rel, dat.BoxRotation0.xyz), dot(rel, dat.BoxRotation1.xyz),
            dot(rel, dat.BoxRotation2.xyz)
        );
        float3 delta = ProjectBox(local, dat.BoxHalf.xyz, skin, 0) - local;
        p += delta.x * dat.BoxRotation0.xyz + delta.y * dat.BoxRotation1.xyz +
             delta.z * dat.BoxRotation2.xyz;
    }
    for (uint i = 0; i < min(cap_set.Count.x, 32u); ++i)
    {
        Capsule c = cap_set.Items[i];
        float3 axis = c.End.xyz - c.Start.xyz;
        float t = saturate(dot(p - c.Start.xyz, axis) / max(dot(axis, axis), 1e-10));
        p = ProjectSphere(p, c.Start.xyz + t * axis, c.Start.w, skin);
    }
    for (uint i = 0; i < bodies; ++i)
    {
        float4 position = RigidBodyBuf[i * 5], halfKind = RigidBodyBuf[i * 5 + 4];
        if (halfKind.w < .5)
            continue;
        float4 q = RigidBodyBuf[i * 5 + 2];
        float3 local = Rotate(float4(-q.xyz, q.w), p - position.xyz);
        if (halfKind.w > 1.5)
            local = ProjectBox(local, halfKind.xyz, bodySkin, transition);
        else
            local = ProjectSphere(local, 0, RigidBodyBuf[i * 5 + 1].w, bodySkin);
        p = Rotate(q, local) + position.xyz;
    }
    return p;
}
