#version 450
// Adapted from tinyNeDO f75915d6b3a58e9aceff3924bcd55795c2e20c84, Apache-2.0.

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(push_constant) uniform TetPC {
    uint num_tets;
} tp;

layout(set = 0, binding = 0, std430) readonly buffer TetsBuf      { uvec4 tets[]; };
layout(set = 0, binding = 1, std430) readonly buffer TetDmInvBuf  { vec4 tet_dm_inv[]; }; // 3 vec4/tet: rows 0,1,2 of Dm^-1
layout(set = 0, binding = 2, std430) readonly buffer TetMatBuf    { vec4 tet_mat[]; };    // (vol, mu, lam, pad)
layout(set = 0, binding = 3, std430) readonly buffer CandidateBuf { vec4 candidate[]; };
layout(set = 0, binding = 4, std430) buffer GradAccBuf { uint grad_acc[]; }; // 8 words per vertex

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

void add_tet_grad(uint v_idx, vec3 g) {
    uint base = v_idx * 8u;
    grad_fix_add(base + 0u, g.x);
    grad_fix_add(base + 1u, g.y);
    grad_fix_add(base + 2u, g.z);
}

void main() {
    uint ti = gl_GlobalInvocationID.x;
    if (ti >= tp.num_tets) return;

    uvec4 t = tets[ti];
    vec3 x0 = candidate[t.x].xyz;
    vec3 d1 = candidate[t.y].xyz - x0;
    vec3 d2 = candidate[t.z].xyz - x0;
    vec3 d3 = candidate[t.w].xyz - x0;

    vec3 r0 = tet_dm_inv[ti * 3u + 0u].xyz;
    vec3 r1 = tet_dm_inv[ti * 3u + 1u].xyz;
    vec3 r2 = tet_dm_inv[ti * 3u + 2u].xyz;

    // F = Ds * Dm^-1 -> columns f0, f1, f2
    vec3 f0 = d1 * r0.x + d2 * r1.x + d3 * r2.x;
    vec3 f1 = d1 * r0.y + d2 * r1.y + d3 * r2.y;
    vec3 f2 = d1 * r0.z + d2 * r1.z + d3 * r2.z;

    vec3 c0 = cross(f1, f2);
    vec3 c1 = cross(f2, f0);
    vec3 c2 = cross(f0, f1);
    float J = dot(f0, c0);

    vec4 mat = tet_mat[ti];
    float vol = mat.x;
    float mu = mat.y;
    float lam = mat.z;
    float scale_j = lam * (J - 1.0 - mu / max(lam, 1.0e-6));

    // First Piola-Kirchhoff stress columns p0, p1, p2
    vec3 p0 = vol * (mu * f0 + scale_j * c0);
    vec3 p1 = vol * (mu * f1 + scale_j * c1);
    vec3 p2 = vol * (mu * f2 + scale_j * c2);

    // Nodal gradients: G = P * Dm^-T -> g_k = p0 * r_k.x + p1 * r_k.y + p2 * r_k.z
    vec3 g1 = p0 * r0.x + p1 * r0.y + p2 * r0.z;
    vec3 g2 = p0 * r1.x + p1 * r1.y + p2 * r1.z;
    vec3 g3 = p0 * r2.x + p1 * r2.y + p2 * r2.z;

    add_tet_grad(t.x, -g1 - g2 - g3);
    add_tet_grad(t.y, g1);
    add_tet_grad(t.z, g2);
    add_tet_grad(t.w, g3);
}
