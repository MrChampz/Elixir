#version 450
// Adapted from tinyNeDO f75915d6b3a58e9aceff3924bcd55795c2e20c84, Apache-2.0.

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

const float FORCE_SCALE = 1024.0;

struct RigidBody {
    vec4 pos_invm;    // xyz = center, w = inv_mass (0 = kinematic)
    vec4 vel_rad;     // xyz = linear vel, w = sphere radius
    vec4 quat;        // xyzw = unit orientation quaternion
    vec4 omega_invi;  // xyz = angular vel, w = inv_inertia
    vec4 half_kind;   // xyz = box half extents, w = kind (0=off, 1=sphere, 2=box)
};

layout(push_constant) uniform RigidPC {
    uint op; // 0=clear_forces, 1=contact_couple, 2=project_sdf, 3=integrate
    uint _pad0;
    uint _pad1;
    uint _pad2;
} pc;

layout(set = 0, binding = 0) uniform RigidParams {
    uint num_verts;
    uint num_bodies;
    float dt;
    float gravity;
    float contact_r;
    float sdf_k;
    float friction;
    float floor_y;
    float restitution;
    float lin_damp;
    float ang_damp;
    float impulse_gain;
} rp;

layout(set = 0, binding = 1, std430) buffer RigidBodyBuf { RigidBody bodies[]; };
layout(set = 0, binding = 2, std430) buffer RigidAccBuf  { int rigid_acc[]; };
layout(set = 0, binding = 3, std430) readonly buffer PosCurrBuf   { vec4 pos_curr[]; };
layout(set = 0, binding = 4, std430) buffer CandidateBuf          { vec4 candidate[]; };
layout(set = 0, binding = 5, std430) readonly buffer VelCurrBuf   { vec4 vel_curr[]; };
layout(set = 0, binding = 6, std430) buffer GradAccBuf { uint grad_acc[]; }; // 8 words per vertex

// Fixed-point gradient scatter: the same formula as grad_fix_add in shaders/physics_grad.wgsl,
// which explains it. grad_acc holds 8 words per vertex (lo.xyz, flags, hi.xyz, unused); the
// grad_resolve pass adds the exact sum to the vertex term after every scatter of the iteration.
const float GRAD_FIX_LIMIT = 16777216.0;

void grad_fix_add(uint word, float c) {
    if (c == 0.0) return;
    float m = abs(c);
    if (!(m < GRAD_FIX_LIMIT)) {
        atomicOr(grad_acc[(word & ~7u) + 3u], 1u);
        return;
    }
    float hm = floor(m);
    uint lo = uint(roundEven((m - hm) * 4294967296.0));
    uint hi = uint(hm);
    if (c < 0.0) {
        hi = ~hi + (lo == 0u ? 1u : 0u);
        lo = 0u - lo;
    }
    uint old = atomicAdd(grad_acc[word], lo);
    uint dh = hi + (old > ~lo ? 1u : 0u);
    if (dh != 0u) atomicAdd(grad_acc[word + 4u], dh);
}

vec3 quat_rot(vec4 q, vec3 v) {
    vec3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

vec3 quat_inv_rot(vec4 q, vec3 v) {
    return quat_rot(vec4(-q.xyz, q.w), v);
}

vec4 eval_rigid_sdf(RigidBody b, vec3 p) {
    vec3 rel = p - b.pos_invm.xyz;
    if (b.half_kind.w < 1.5) {
        float d = max(length(rel), 1.0e-6);
        return vec4(rel / d, d - b.vel_rad.w);
    }
    vec3 lp = quat_inv_rot(b.quat, rel);
    vec3 q = abs(lp) - b.half_kind.xyz;
    vec3 sgn = vec3(lp.x >= 0.0 ? 1.0 : -1.0,
                    lp.y >= 0.0 ? 1.0 : -1.0,
                    lp.z >= 0.0 ? 1.0 : -1.0);
    vec3 out_v = max(q, vec3(0.0));
    float out_d = length(out_v);
    float dist;
    vec3 ln;
    if (out_d > 1.0e-7) {
        dist = out_d;
        ln = sgn * (out_v / out_d);
    } else {
        if (q.x >= q.y && q.x >= q.z) { dist = q.x; ln = vec3(sgn.x, 0.0, 0.0); }
        else if (q.y >= q.z)          { dist = q.y; ln = vec3(0.0, sgn.y, 0.0); }
        else                          { dist = q.z; ln = vec3(0.0, 0.0, sgn.z); }
    }
    return vec4(normalize(quat_rot(b.quat, ln)), dist);
}

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (pc.op == 0u) {
        if (i < rp.num_bodies * 8u) {
            rigid_acc[i] = 0;
        }
        return;
    }

    if (pc.op == 1u) {
        if (i >= rp.num_verts || rp.num_bodies == 0u) return;
        vec3 x = candidate[i].xyz;
        vec3 xp = pos_curr[i].xyz;
        float eps = max(0.01 * rp.dt, 1.0e-6);

        for (uint bi = 0u; bi < rp.num_bodies; ++bi) {
            RigidBody b = bodies[bi];
            if (b.half_kind.w < 0.5) continue;
            vec4 sdf = eval_rigid_sdf(b, x);
            float pen = max(rp.contact_r - sdf.w, 0.0);
            if (pen <= 0.0) continue;

            vec3 n = sdf.xyz;
            vec3 r_arm = x - b.pos_invm.xyz;
            vec3 surf_v = b.vel_rad.xyz + cross(b.omega_invi.xyz, r_arm);
            vec3 rel_u = (x - xp) - rp.dt * surf_v;

            float load = 3.0 * rp.sdf_k * pen * pen;
            vec3 g_col = -load * n;
            vec3 u_t = rel_u - dot(rel_u, n) * n;
            float s = length(u_t);
            if (s > 1.0e-8 && rp.friction > 0.0) {
                float dpsi = (s < eps) ? ((2.0 * s) / eps - (s * s) / (eps * eps)) : 1.0;
                g_col += (rp.friction * load * dpsi / s) * u_t;
            }

            uint base = i * 8u;
            grad_fix_add(base + 0u, g_col.x);
            grad_fix_add(base + 1u, g_col.y);
            grad_fix_add(base + 2u, g_col.z);

            if (b.pos_invm.w > 0.0) {
                vec3 f_rb = clamp(g_col * rp.impulse_gain, vec3(-400.0), vec3(400.0));
                vec3 tau_rb = clamp(cross(r_arm, f_rb), vec3(-200.0), vec3(200.0));
                uint ab = bi * 8u;
                atomicAdd(rigid_acc[ab + 0u], int(round(f_rb.x * FORCE_SCALE)));
                atomicAdd(rigid_acc[ab + 1u], int(round(f_rb.y * FORCE_SCALE)));
                atomicAdd(rigid_acc[ab + 2u], int(round(f_rb.z * FORCE_SCALE)));
                atomicAdd(rigid_acc[ab + 3u], int(round(tau_rb.x * FORCE_SCALE)));
                atomicAdd(rigid_acc[ab + 4u], int(round(tau_rb.y * FORCE_SCALE)));
                atomicAdd(rigid_acc[ab + 5u], int(round(tau_rb.z * FORCE_SCALE)));
            }
        }
        return;
    }

    if (pc.op == 2u) {
        if (i >= rp.num_verts || rp.num_bodies == 0u) return;
        if (vel_curr[i].w > 0.5) return;
        vec3 p = candidate[i].xyz;
        for (uint bi = 0u; bi < rp.num_bodies; ++bi) {
            RigidBody b = bodies[bi];
            if (b.half_kind.w < 0.5) continue;
            vec4 sdf = eval_rigid_sdf(b, p);
            if (sdf.w < rp.contact_r * 0.5) p += (rp.contact_r * 0.5 - sdf.w) * sdf.xyz;
        }
        candidate[i] = vec4(p, candidate[i].w);
        return;
    }

    if (pc.op == 3u) {
        uint bi = i;
        if (bi >= rp.num_bodies) return;
        RigidBody b = bodies[bi];
        if (b.half_kind.w < 0.5 || b.pos_invm.w <= 0.0) return;

        uint ab = bi * 8u;
        float inv_s = 1.0 / FORCE_SCALE;
        vec3 f_ext = vec3(float(rigid_acc[ab + 0u]), float(rigid_acc[ab + 1u]), float(rigid_acc[ab + 2u])) * inv_s;
        vec3 tau_ext = vec3(float(rigid_acc[ab + 3u]), float(rigid_acc[ab + 4u]), float(rigid_acc[ab + 5u])) * inv_s;

        float damp_l = exp(-rp.lin_damp * rp.dt);
        float damp_a = exp(-rp.ang_damp * rp.dt);
        vec3 v = b.vel_rad.xyz * damp_l + rp.dt * (f_ext * b.pos_invm.w + vec3(0.0, -rp.gravity, 0.0));
        vec3 w = b.omega_invi.xyz * damp_a + rp.dt * (tau_ext * b.omega_invi.w);
        v = clamp(v, vec3(-8.0), vec3(8.0));
        w = clamp(w, vec3(-10.0), vec3(10.0));

        vec3 pos = b.pos_invm.xyz + rp.dt * v;
        vec4 q = b.quat;
        vec4 dq = 0.5 * rp.dt * vec4(
             w.x * q.w + w.y * q.z - w.z * q.y,
            -w.x * q.z + w.y * q.w + w.z * q.x,
             w.x * q.y - w.y * q.x + w.z * q.w,
            -w.x * q.x - w.y * q.y - w.z * q.z
        );
        b.quat = normalize(q + dq);
        // Use the actual support height in the final orientation. A bounding-radius
        // approximation leaves a resting box floating above both floor and cloth.
        float min_y = b.vel_rad.w;
        if (b.half_kind.w >= 1.5) {
            vec3 local_up = quat_inv_rot(b.quat, vec3(0.0, 1.0, 0.0));
            min_y = dot(abs(local_up), b.half_kind.xyz);
        }
        if (pos.y < rp.floor_y + min_y) {
            pos.y = rp.floor_y + min_y;
            if (v.y < 0.0) v.y = -v.y * rp.restitution;
            v.x *= 0.92; v.z *= 0.92;
            w *= 0.94;
        }
        b.pos_invm = vec4(pos, b.pos_invm.w);
        b.vel_rad = vec4(v, b.vel_rad.w);
        b.omega_invi = vec4(w, b.omega_invi.w);
        bodies[bi] = b;
    }
}
