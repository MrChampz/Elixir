#version 450
// Adapted from tinyNeDO f75915d6b3a58e9aceff3924bcd55795c2e20c84, Apache-2.0.

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(push_constant) uniform VoxelPC {
    uint op; // 0 = voxel_sdf_grad, 1 = voxel_sdf_project
    uint _p0;
    uint _p1;
    uint _p2;
} pc;

layout(set = 0, binding = 0) uniform VoxelSdfParams {
    vec4 bmin;     // xyz = world AABB min, w = active (>0.5)
    vec4 inv_size; // xyz = 1 / (bmax - bmin), w = dt
    vec4 contact;  // x = contact_r, y = sdf_k, z = friction, w = num_verts (as float)
} vsdf;

// Separate image/sampler bindings use the engine descriptor API.
layout(set = 0, binding = 1) uniform texture3D sdf_image;
layout(set = 0, binding = 6) uniform sampler sdf_sampler;
layout(set = 0, binding = 2, std430) readonly buffer PosCurrBuf   { vec4 pos_curr[]; };
layout(set = 0, binding = 3, std430) buffer CandidateBuf          { vec4 candidate[]; };
layout(set = 0, binding = 4, std430) readonly buffer VelCurrBuf   { vec4 vel_curr[]; };
layout(set = 0, binding = 5, std430) buffer GradAccBuf { uint grad_acc[]; }; // 8 words per vertex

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

void main() {
    uint i = gl_GlobalInvocationID.x;
    uint nverts = uint(vsdf.contact.w);
    if (vsdf.bmin.w < 0.5 || i >= nverts) return;

    if (pc.op == 0u) {
        vec3 x = candidate[i].xyz;
        vec3 uvw = (x - vsdf.bmin.xyz) * vsdf.inv_size.xyz;
        if (any(lessThan(uvw, vec3(0.01))) || any(greaterThan(uvw, vec3(0.99)))) return;

        vec4 s4 = textureLod(sampler3D(sdf_image, sdf_sampler), uvw, 0.0);
        float pen = max(vsdf.contact.x - s4.w, 0.0);
        if (pen <= 0.0) return;

        float n_len = length(s4.xyz);
        if (n_len < 1.0e-5) return;
        vec3 n = s4.xyz / n_len;

        float load = 3.0 * vsdf.contact.y * pen * pen;
        vec3 g = -load * n;
        vec3 rel_u = x - pos_curr[i].xyz;
        vec3 u_t = rel_u - dot(rel_u, n) * n;
        float s = length(u_t);
        float eps = max(0.01 * vsdf.inv_size.w, 1.0e-6);
        if (s > 1.0e-8 && vsdf.contact.z > 0.0) {
            float dpsi = (s < eps) ? ((2.0 * s) / eps - (s * s) / (eps * eps)) : 1.0;
            g += (vsdf.contact.z * load * dpsi / s) * u_t;
        }

        uint base = i * 8u;
        grad_fix_add(base + 0u, g.x);
        grad_fix_add(base + 1u, g.y);
        grad_fix_add(base + 2u, g.z);
    } else {
        if (vel_curr[i].w > 0.5) return;
        vec3 p = candidate[i].xyz;
        vec3 uvw = (p - vsdf.bmin.xyz) * vsdf.inv_size.xyz;
        if (any(lessThan(uvw, vec3(0.01))) || any(greaterThan(uvw, vec3(0.99)))) return;

        vec4 s4 = textureLod(sampler3D(sdf_image, sdf_sampler), uvw, 0.0);
        if (s4.w < 0.0) {
            float n_len = length(s4.xyz);
            if (n_len > 1.0e-5) {
                candidate[i] = vec4(p - s4.w * (s4.xyz / n_len), candidate[i].w);
            }
        }
    }
}
