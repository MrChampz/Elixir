#version 450
// Adapted from tinyNeDO f75915d6b3a58e9aceff3924bcd55795c2e20c84, Apache-2.0.

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(push_constant) uniform RodPC {
    uint op; // 0 = rod_stretch_bend_grad, 1 = build_rod_ribbons
    uint num_strands;
    uint nodes_per_strand;
    uint _p0;
    vec4 cam_pos_width; // xyz = cam_pos, w = base half-width
} pc;

layout(set = 0, binding = 0) uniform RodParams {
    uint num_segs;
    uint num_bends;
    uint _p0;
    uint _p1;
    vec4 wind_drag; // xyz = wind vel (m/s), w = strand drag coeff
} rdp;

layout(set = 0, binding = 1, std430) readonly buffer RodSegsBuf     { uvec2 rod_segs[]; };
layout(set = 0, binding = 2, std430) readonly buffer RodSegMetaBuf  { vec4 rod_seg_meta[]; };
layout(set = 0, binding = 3, std430) readonly buffer RodBendsBuf    { uvec4 rod_bends[]; };
layout(set = 0, binding = 4, std430) readonly buffer RodBendMetaBuf { vec4 rod_bend_meta[]; };
layout(set = 0, binding = 5, std430) readonly buffer CandidateBuf   { vec4 candidate[]; };
layout(set = 0, binding = 6, std430) readonly buffer VelCurrBuf     { vec4 vel_curr[]; };
layout(set = 0, binding = 7, std430) buffer GradAccBuf { uint grad_acc[]; }; // 8 words per vertex
layout(set = 0, binding = 8, std430) readonly buffer PosCurrBuf     { vec4 pos_curr[]; };
layout(set = 0, binding = 9, std430) writeonly buffer RibbonPosBuf  { vec4 ribbon_pos[]; };
layout(set = 0, binding = 10, std430) writeonly buffer RibbonNrmBuf { vec4 ribbon_norm[]; };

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

void add_grad_rd(uint v_idx, vec3 g) {
    uint base = v_idx * 8u;
    grad_fix_add(base + 0u, g.x);
    grad_fix_add(base + 1u, g.y);
    grad_fix_add(base + 2u, g.z);
}

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (pc.op == 0u) {
        if (idx < rdp.num_segs) {
            uvec2 seg = rod_segs[idx];
            vec4 smeta = rod_seg_meta[idx];
            vec3 x0 = candidate[seg.x].xyz;
            vec3 x1 = candidate[seg.y].xyz;
            vec3 e = x1 - x0;
            float len = length(e);
            if (len > 1.0e-7) {
                vec3 dir = e / len;
                vec3 f_s = smeta.y * (len - smeta.x) * dir;
                vec3 g_aero = vec3(0.0);
                if (rdp.wind_drag.w > 0.0) {
                    vec3 vm = 0.5 * (vel_curr[seg.x].xyz + vel_curr[seg.y].xyz);
                    vec3 v_rel = rdp.wind_drag.xyz - vm;
                    float vm_len = length(v_rel);
                    if (vm_len > 20.0) v_rel *= (20.0 / vm_len);
                    vec3 v_perp = v_rel - dot(v_rel, dir) * dir;
                    vec3 f_w = (rdp.wind_drag.w * smeta.x) * (v_perp * length(v_perp) + 0.25 * v_rel);
                    g_aero = -0.5 * f_w;
                }
                add_grad_rd(seg.x, -f_s + g_aero);
                add_grad_rd(seg.y,  f_s + g_aero);
            }
        }
        if (idx < rdp.num_bends) {
            uvec4 b = rod_bends[idx];
            vec4 bm = rod_bend_meta[idx];
            vec3 x0 = candidate[b.x].xyz;
            vec3 x1 = candidate[b.y].xyz;
            vec3 x2 = candidate[b.z].xyz;
            float inv0 = 1.0 / max(bm.y, 1.0e-5);
            float inv1 = 1.0 / max(bm.z, 1.0e-5);
            vec3 t0 = (x1 - x0) * inv0;
            vec3 t1 = (x2 - x1) * inv1;
            vec3 kappa = t1 - t0;
            float kb = bm.x;
            vec3 g0 = (kb * inv0) * kappa;
            vec3 g2 = (kb * inv1) * kappa;
            vec3 g1 = -g0 - g2;
            add_grad_rd(b.x, g0);
            add_grad_rd(b.y, g1);
            add_grad_rd(b.z, g2);
        }
    } else {
        uint total = pc.num_strands * pc.nodes_per_strand;
        if (idx >= total) return;
        uint s = idx / pc.nodes_per_strand;
        uint k = idx % pc.nodes_per_strand;
        uint base = s * pc.nodes_per_strand;

        vec3 p = pos_curr[idx].xyz;
        vec3 p_prev = pos_curr[base + (k == 0u ? 0u : k - 1u)].xyz;
        vec3 p_next = pos_curr[base + min(k + 1u, pc.nodes_per_strand - 1u)].xyz;
        vec3 tang = p_next - p_prev;
        float tl = length(tang);
        tang = (tl > 1.0e-6) ? (tang / tl) : vec3(0.0, -1.0, 0.0);

        vec3 to_cam = normalize(pc.cam_pos_width.xyz - p);
        vec3 side = cross(tang, to_cam);
        float sl = length(side);
        side = (sl > 1.0e-5) ? (side / sl) : vec3(1.0, 0.0, 0.0);
        vec3 nrm = normalize(cross(side, tang));

        float u = float(k) / float(max(pc.nodes_per_strand - 1u, 1u));
        float hw = pc.cam_pos_width.w * (1.0 - 0.85 * u * u);
        ribbon_pos[idx * 2u + 0u] = vec4(p - side * hw, 1.0);
        ribbon_pos[idx * 2u + 1u] = vec4(p + side * hw, 1.0);
        ribbon_norm[idx * 2u + 0u] = vec4(normalize(nrm - side * 0.25), 0.0);
        ribbon_norm[idx * 2u + 1u] = vec4(normalize(nrm + side * 0.25), 0.0);
    }
}
