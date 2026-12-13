#version 450
// Adapted from tinyNeDO f75915d6b3a58e9aceff3924bcd55795c2e20c84, Apache-2.0.

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

// Self-contact broadphase and contact gradients: the port of section 4 of
// shaders/physics_grad.wgsl (which explains the method) and of its contact gradient kernels.
// Per pair type (faces for VT, edges for EE), each broadphase:
//   BP_CLEAR    the bucket counts and the largest half-extent H (the VT clear also zeroes both
//               pair counts)
//   BP_EXTENT   each element's box (candidate positions) into *_elems, and H
//   BP_COUNT    the element's cell (its box centre over the cell size 1.01 * (query radius +
//               min(H, H limit))), the bucket's element count and the element's rank in it
//   BP_SCAN, BP_SCAN_ADD   the counts into the buckets' starts
//   BP_SCATTER  the element's box record to *_cells[start + rank]
//   BP_QUERY_*  every cell the query's box, widened by one cell, touches (at most 5 per axis),
//               every element there (no cap), each taken only from its own cell (cell_key), so
//               no pair is listed twice; pairs appended in batches of PAIR_BATCH
// then BP_CHECK records the statistics and, when a pair buffer overflowed, the dispatch sizes of
// the deterministic rebuild (BP_SCAN over the per-query counts, BP_REBUILD_*): queries keep their
// pairs in index order up to the first that does not fit, the same in every run. BP_INDIRECT
// writes the pair passes' dispatch sizes. The contact gradients add into the fixed-point
// accumulator grad_acc (grad_fix_add), so the sum does not depend on the order of the pairs.
layout(push_constant) uniform BroadPC {
    uint op;
    uint a;    // pair type (0 VT, 1 EE); for BP_SCAN/BP_SCAN_ADD the data (0 VT table, 1 EE table, 2 VT q, 3 EE q)
    uint n;    // BP_SCAN/BP_SCAN_ADD: entries
    uint bs;   // BP_SCAN/BP_SCAN_ADD: first word of block_sums this scan uses
} pc;

const uint BP_CLEAR = 0u;
const uint BP_EXTENT = 1u;
const uint BP_COUNT = 2u;
const uint BP_SCAN = 3u;
const uint BP_SCAN_ADD = 4u;
const uint BP_SCATTER = 5u;
const uint BP_QUERY_VT = 6u;
const uint BP_QUERY_EE = 7u;
const uint BP_CHECK = 8u;
const uint BP_REBUILD_VT = 9u;
const uint BP_REBUILD_EE = 10u;
const uint BP_INDIRECT = 11u;
const uint VT_GRAD = 12u;
const uint EE_GRAD = 13u;

layout(set = 0, binding = 0, std140) uniform SimParams {
    uint num_verts;
    uint num_faces;
    uint num_hinges;
    uint num_edges;
    float dt;
    float gravity;
    float damping;
    float mu;
    float bulk;
    float stretch_slope;
    float contact_r;
    float contact_k;
    float friction;
    float friction_eps;
    float query_radius;
    float curv_thresh;
    vec4 pull_target;
    uint pull_vertex;
    uint max_vt_pairs;
    float rest_excl_r2;
    uint hash_table_mask;
    vec4 sphere_pos;
    vec4 sphere_vel;
    vec4 box_pos;
    vec4 box_half;
    vec4 box_rot0;
    vec4 box_rot1;
    vec4 box_rot2;
    uvec4 ee_params;
    vec4 wind_vec;
    vec4 aniso_params;
} sim;

layout(set = 0, binding = 1, std430) readonly buffer FacesBuf     { uvec4 faces[]; };
layout(set = 0, binding = 2, std430) readonly buffer EdgesBuf     { uvec2 edges[]; };
layout(set = 0, binding = 3, std430) readonly buffer RestPosBuf   { vec4 rest_pos[]; };
layout(set = 0, binding = 4, std430) readonly buffer PosCurrBuf   { vec4 pos_curr[]; };
layout(set = 0, binding = 5, std430) buffer CandidateBuf { vec4 candidate[]; };
layout(set = 0, binding = 6, std430) buffer GradAccBuf            { uint grad_acc[]; };    // 8 per vertex
layout(set = 0, binding = 7, std430) buffer VtTableBuf            { uint vt_table[]; };    // starts, counts, state
layout(set = 0, binding = 8, std430) buffer VtCellsBuf            { uvec4 vt_cells[]; };   // box records, bucket order
layout(set = 0, binding = 9, std430) buffer VtPairsBuf            { uvec2 vt_pairs[]; };
layout(set = 0, binding = 10, std430) buffer PairCountsBuf        { uint pair_counts[]; }; // [0]=vt, [1]=ee
layout(set = 0, binding = 11, std430) buffer EePairsBuf           { uvec2 ee_pairs[]; };
// Dispatch arguments, 4 words each: [0] VT pairs, [1] EE pairs (BP_INDIRECT); [2..4] VT rebuild
// scan, scan add, rebuild; [5..7] the same for EE (BP_CHECK).
layout(set = 0, binding = 12, std430) buffer IndirectBuf          { uint indirect_args[]; };
layout(set = 0, binding = 13, std430) buffer VtElemsBuf           { uvec4 vt_elems[]; };   // box records, element order
layout(set = 0, binding = 14, std430) buffer VtRankBuf            { uvec2 vt_rank[]; };    // rank in bucket, bucket
layout(set = 0, binding = 15, std430) buffer VtQBuf               { uint vt_q[]; };        // pairs per query, offsets
layout(set = 0, binding = 16, std430) buffer EeTableBuf           { uint ee_table[]; };
layout(set = 0, binding = 17, std430) buffer EeCellsBuf           { uvec4 ee_cells[]; };
layout(set = 0, binding = 18, std430) buffer EeElemsBuf           { uvec4 ee_elems[]; };
layout(set = 0, binding = 19, std430) buffer EeRankBuf            { uvec2 ee_rank[]; };
layout(set = 0, binding = 20, std430) buffer EeQBuf               { uint ee_q[]; };
layout(set = 0, binding = 21, std430) buffer BlockSumsBuf         { uint block_sums[]; };

// State words after each table's 2 * T bucket words (T = hash_table_mask + 1), as in
// physics_grad.wgsl and broadphase.js.
const uint S_H = 0u;           // largest element half-extent, f32 bits
const uint S_KEPT = 1u;        // pairs the rebuild kept
const uint S_HLIM = 2u;        // H used for the cell size is at most this (f32 bits, set by the host)
const uint S_RAN = 3u;         // 1 once this pair type's broadphase ran (BP_CHECK counts and resets it)
const uint S_MAX_TOTAL = 4u;
const uint S_OVERFLOWS = 5u;
const uint S_BROADPHASES = 6u;
const uint S_MAX_H = 7u;
const uint S_H_CAPPED = 8u;
const uint BP_NONE = 0xffffffffu;
const uint PAIR_BATCH = 8u;
const uint SCAN_BLOCK = 1024u; // 16 entries per thread

shared uint wg_h;
shared uint wsum[64];

// ---- Fixed-point gradient scatter: the same formula as grad_fix_add in physics_grad.wgsl,
// which explains it. grad_acc holds 8 words per vertex (lo.xyz, flags, hi.xyz, unused).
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

void add_grad_vec3(uint v_idx, vec3 g) {
    uint base = v_idx * 8u;
    grad_fix_add(base + 0u, g.x);
    grad_fix_add(base + 1u, g.y);
    grad_fix_add(base + 2u, g.z);
}

// ---- Per pair type access (t 0: VT, 1: EE). t comes from the push constant, so every branch
// below is uniform.
uint tbl_load(uint t, uint i) { return t == 0u ? vt_table[i] : ee_table[i]; }
void tbl_store(uint t, uint i, uint v) { if (t == 0u) vt_table[i] = v; else ee_table[i] = v; }
uint tbl_add(uint t, uint i, uint v) { if (t == 0u) return atomicAdd(vt_table[i], v); return atomicAdd(ee_table[i], v); }
void tbl_max(uint t, uint i, uint v) { if (t == 0u) atomicMax(vt_table[i], v); else atomicMax(ee_table[i], v); }
uvec4 elems_load(uint t, uint i) { return t == 0u ? vt_elems[i] : ee_elems[i]; }
void elems_store(uint t, uint i, uvec4 r) { if (t == 0u) vt_elems[i] = r; else ee_elems[i] = r; }
void cells_store(uint t, uint i, uvec4 r) { if (t == 0u) vt_cells[i] = r; else ee_cells[i] = r; }
uvec2 rank_load(uint t, uint i) { return t == 0u ? vt_rank[i] : ee_rank[i]; }
void rank_store(uint t, uint i, uvec2 r) { if (t == 0u) vt_rank[i] = r; else ee_rank[i] = r; }

uint scan_load(uint i) {
    if (pc.a == 0u) return vt_table[i];
    if (pc.a == 1u) return ee_table[i];
    if (pc.a == 2u) return vt_q[i];
    return ee_q[i];
}
void scan_store(uint i, uint v) {
    if (pc.a == 0u) vt_table[i] = v;
    else if (pc.a == 1u) ee_table[i] = v;
    else if (pc.a == 2u) vt_q[i] = v;
    else ee_q[i] = v;
}

uint bp_state(uint k) { return 2u * (sim.hash_table_mask + 1u) + k; }

float bp_cell_size(uint t) {
    // Both are non-negative f32 bits, so the unsigned minimum is the float minimum.
    uint h = min(tbl_load(t, bp_state(S_H)), tbl_load(t, bp_state(S_HLIM)));
    return max((sim.query_radius + uintBitsToFloat(h)) * 1.01, 1.0e-4);
}

ivec3 bp_cell(vec3 x, float s) {
    return ivec3(clamp(floor(x / s), vec3(-2147483520.0), vec3(2147483520.0)));
}

uint cell_bucket(ivec3 c) {
    uint h = (uint(c.x) * 73856093u) ^ (uint(c.y) * 19349663u) ^ (uint(c.z) * 83492791u);
    return h & sim.hash_table_mask;
}

// The cells a query visits beyond c0 on each axis (see bp_window in physics_grad.wgsl).
ivec3 bp_window(ivec3 c0, ivec3 c1) {
    return clamp(c1 - c0, ivec3(0), ivec3(4));
}

// Distinct for any two cells less than 1024 cells apart on every axis.
uint cell_key(ivec3 c) {
    uvec3 u = uvec3(c) & uvec3(1023u);
    return u.x | (u.y << 10u) | (u.z << 20u);
}

uint bp_half_extent(vec3 lo, vec3 hi) {
    vec3 h = 0.5 * (hi - lo);
    return floatBitsToUint(max(h.x, max(h.y, h.z)));
}

void set_args(uint i, uint x) {
    indirect_args[4u * i] = x;
    indirect_args[4u * i + 1u] = 1u;
    indirect_args[4u * i + 2u] = 1u;
    indirect_args[4u * i + 3u] = 0u;
}

// ---- Stages
void op_clear(uint gid) {
    uint t = pc.a;
    uint T = sim.hash_table_mask + 1u;
    if (gid < T) tbl_store(t, T + gid, 0u);
    if (gid == 0u) {
        tbl_store(t, bp_state(S_H), 0u);
        tbl_store(t, bp_state(S_RAN), 1u);
        if (t == 0u) pair_counts[0] = 0u;
        pair_counts[1] = 0u;
    }
}

void op_extent(uint gid, uint li) {
    uint t = pc.a;
    if (li == 0u) wg_h = 0u;
    memoryBarrierShared();
    barrier();
    if (t == 0u) {
        if (gid < sim.num_faces) {
            uvec4 f = faces[gid];
            if (f.w != 0u) {
                vt_elems[2u * gid] = uvec4(0u, 0u, 0u, BP_NONE);
                vt_elems[2u * gid + 1u] = uvec4(0u);
            } else {
                vec3 a = candidate[f.x].xyz;
                vec3 b = candidate[f.y].xyz;
                vec3 c = candidate[f.z].xyz;
                vec3 lo = min(a, min(b, c));
                vec3 hi = max(a, max(b, c));
                vt_elems[2u * gid] = uvec4(floatBitsToUint(lo), gid);
                vt_elems[2u * gid + 1u] = uvec4(floatBitsToUint(hi), 0u);
                atomicMax(wg_h, bp_half_extent(lo, hi));
            }
        }
    } else {
        if (gid < sim.num_edges) {
            uvec2 e = edges[gid];
            vec3 p = candidate[e.x].xyz;
            vec3 q = candidate[e.y].xyz;
            vec3 lo = min(p, q);
            vec3 hi = max(p, q);
            ee_elems[2u * gid] = uvec4(floatBitsToUint(lo), gid);
            ee_elems[2u * gid + 1u] = uvec4(floatBitsToUint(hi), 0u);
            atomicMax(wg_h, bp_half_extent(lo, hi));
        }
    }
    memoryBarrierShared();
    barrier();
    if (li == 0u) tbl_max(t, bp_state(S_H), wg_h);
}

void op_count(uint e) {
    uint t = pc.a;
    if (e >= (t == 0u ? sim.num_faces : sim.num_edges)) return;
    uvec4 r0 = elems_load(t, 2u * e);
    if (r0.w == BP_NONE) {
        rank_store(t, e, uvec2(BP_NONE, 0u));
        return;
    }
    uvec4 r1 = elems_load(t, 2u * e + 1u);
    vec3 centre = 0.5 * (uintBitsToFloat(r0.xyz) + uintBitsToFloat(r1.xyz));
    ivec3 cell = bp_cell(centre, bp_cell_size(t));
    uint b = cell_bucket(cell);
    uint T = sim.hash_table_mask + 1u;
    rank_store(t, e, uvec2(tbl_add(t, T + b, 1u), b));
    elems_store(t, 2u * e + 1u, uvec4(r1.xyz, cell_key(cell)));
}

void op_scatter(uint e) {
    uint t = pc.a;
    if (e >= (t == 0u ? sim.num_faces : sim.num_edges)) return;
    uvec2 rb = rank_load(t, e);
    if (rb.x == BP_NONE) return;
    uint slot = tbl_load(t, rb.y) + rb.x;
    cells_store(t, 2u * slot, elems_load(t, 2u * e));
    cells_store(t, 2u * slot + 1u, elems_load(t, 2u * e + 1u));
}

// Exclusive prefix sum of pc.n entries, in blocks of SCAN_BLOCK: tables from their counts
// [T, 2T) into their starts [0, T); per-query pair counts [0, Q) into offsets [Q, 2Q).
void op_scan_blocks(uint wid, uint li) {
    uint n = pc.n;
    uint src = pc.a < 2u ? n : 0u;
    uint dst = pc.a < 2u ? 0u : n;
    uint base = wid * SCAN_BLOCK + li * 16u;
    uint v[16];
    uint tsum = 0u;
    for (uint k = 0u; k < 16u; ++k) {
        v[k] = (base + k < n) ? scan_load(src + base + k) : 0u;
        tsum += v[k];
    }
    wsum[li] = tsum;
    memoryBarrierShared();
    barrier();
    for (uint o = 1u; o < 64u; o <<= 1u) {
        uint x = (li >= o) ? wsum[li - o] : 0u;
        memoryBarrierShared();
        barrier();
        wsum[li] += x;
        memoryBarrierShared();
        barrier();
    }
    uint run = wsum[li] - tsum;
    for (uint k = 0u; k < 16u; ++k) {
        if (base + k < n) scan_store(dst + base + k, run);
        run += v[k];
    }
    if (li == 63u) block_sums[pc.bs + wid] = wsum[63];
}

void op_scan_add(uint wid, uint li) {
    uint n = pc.n;
    uint dst = pc.a < 2u ? 0u : n;
    uint acc = 0u;
    for (uint j = li; j < wid; j += 64u) acc += block_sums[pc.bs + j];
    wsum[li] = acc;
    memoryBarrierShared();
    barrier();
    for (uint o = 32u; o > 0u; o >>= 1u) {
        if (li < o) wsum[li] += wsum[li + o];
        memoryBarrierShared();
        barrier();
    }
    uint off = wsum[0];
    uint base = wid * SCAN_BLOCK + li * 16u;
    for (uint k = 0u; k < 16u; ++k) {
        if (base + k < n) scan_store(dst + base + k, scan_load(dst + base + k) + off);
    }
}

void flush_vt(uint v_id, uint batch[PAIR_BATCH], uint nb) {
    uint base = atomicAdd(pair_counts[0], nb);
    for (uint k = 0u; k < nb; ++k) {
        if (base + k < sim.max_vt_pairs) vt_pairs[base + k] = uvec2(v_id, batch[k]);
    }
}

void flush_ee(uint e0, uint batch[PAIR_BATCH], uint nb) {
    uint base = atomicAdd(pair_counts[1], nb);
    for (uint k = 0u; k < nb; ++k) {
        if (base + k < sim.ee_params.x) ee_pairs[base + k] = uvec2(e0, batch[k]);
    }
}

// The VT pairs of vertex v_id: appended (rebuild false) or written from vt_pairs[off]
// (rebuild true). Returns how many there are.
uint visit_vt(uint v_id, bool rebuild, uint off) {
    vec3 p = candidate[v_id].xyz;
    vec4 rv = rest_pos[v_id];
    float s = bp_cell_size(0u);
    float r2 = sim.query_radius * sim.query_radius;
    uint T = sim.hash_table_mask + 1u;
    ivec3 c0 = bp_cell(p - vec3(s), s);
    ivec3 nc = bp_window(c0, bp_cell(p + vec3(s), s));
    uint batch[PAIR_BATCH];
    uint nb = 0u;
    uint n = 0u;
    for (int dz = 0; dz <= nc.z; ++dz) {
        for (int dy = 0; dy <= nc.y; ++dy) {
            for (int dx = 0; dx <= nc.x; ++dx) {
                ivec3 cell = c0 + ivec3(dx, dy, dz);
                uint key = cell_key(cell);
                uint b = cell_bucket(cell);
                // Clamped to the element count, so a corrupt table cannot make the loop long.
                uint beg = min(vt_table[b], sim.num_faces);
                uint end = min(beg + vt_table[T + b], sim.num_faces);
                for (uint i = beg; i < end; ++i) {
                    uvec4 r1 = vt_cells[2u * i + 1u];
                    if (r1.w != key) continue;
                    uvec4 r0 = vt_cells[2u * i];
                    vec3 gap = max(max(uintBitsToFloat(r0.xyz) - p, p - uintBitsToFloat(r1.xyz)), vec3(0.0));
                    if (!(dot(gap, gap) <= r2)) continue;
                    uint f_id = r0.w;
                    uvec4 f = faces[f_id];
                    if (v_id == f.x || v_id == f.y || v_id == f.z) continue;
                    vec4 ra = rest_pos[f.x];
                    if (abs(rv.w - ra.w) < 0.5) {
                        vec3 rc = (ra.xyz + rest_pos[f.y].xyz + rest_pos[f.z].xyz) * (1.0 / 3.0);
                        vec3 rd = rv.xyz - rc;
                        if (dot(rd, rd) < sim.rest_excl_r2) continue;
                    }
                    if (rebuild) {
                        if (off + n < sim.max_vt_pairs) vt_pairs[off + n] = uvec2(v_id, f_id);
                    } else {
                        batch[nb] = f_id;
                        nb++;
                        if (nb == PAIR_BATCH) {
                            flush_vt(v_id, batch, nb);
                            nb = 0u;
                        }
                    }
                    n++;
                }
            }
        }
    }
    if (nb > 0u) flush_vt(v_id, batch, nb);
    return n;
}

// The EE pairs (e0, e1 > e0) of edge e0, as visit_vt.
uint visit_ee(uint e0, bool rebuild, uint off) {
    uvec2 ea = edges[e0];
    vec3 p0 = candidate[ea.x].xyz;
    vec3 q0 = candidate[ea.y].xyz;
    vec3 lo0 = min(p0, q0);
    vec3 hi0 = max(p0, q0);
    vec4 ra0 = rest_pos[ea.x];
    vec3 rmid0 = 0.5 * (ra0.xyz + rest_pos[ea.y].xyz);
    float s = bp_cell_size(1u);
    float r2 = sim.query_radius * sim.query_radius;
    uint max_ee = sim.ee_params.x;
    uint T = sim.hash_table_mask + 1u;
    ivec3 c0 = bp_cell(lo0 - vec3(s), s);
    ivec3 nc = bp_window(c0, bp_cell(hi0 + vec3(s), s));
    uint batch[PAIR_BATCH];
    uint nb = 0u;
    uint n = 0u;
    for (int dz = 0; dz <= nc.z; ++dz) {
        for (int dy = 0; dy <= nc.y; ++dy) {
            for (int dx = 0; dx <= nc.x; ++dx) {
                ivec3 cell = c0 + ivec3(dx, dy, dz);
                uint key = cell_key(cell);
                uint b = cell_bucket(cell);
                // Clamped to the element count, so a corrupt table cannot make the loop long.
                uint beg = min(ee_table[b], sim.num_edges);
                uint end = min(beg + ee_table[T + b], sim.num_edges);
                for (uint i = beg; i < end; ++i) {
                    uvec4 r1 = ee_cells[2u * i + 1u];
                    if (r1.w != key) continue;
                    uvec4 r0 = ee_cells[2u * i];
                    uint e1 = r0.w;
                    if (e0 >= e1) continue;
                    vec3 gap = max(max(lo0 - uintBitsToFloat(r1.xyz), uintBitsToFloat(r0.xyz) - hi0), vec3(0.0));
                    if (!(dot(gap, gap) <= r2)) continue;
                    uvec2 eb = edges[e1];
                    if (ea.x == eb.x || ea.x == eb.y || ea.y == eb.x || ea.y == eb.y) continue;
                    vec4 rb0 = rest_pos[eb.x];
                    if (abs(ra0.w - rb0.w) < 0.5) {
                        vec3 rmid1 = 0.5 * (rb0.xyz + rest_pos[eb.y].xyz);
                        vec3 rd = rmid0 - rmid1;
                        if (dot(rd, rd) < sim.rest_excl_r2) continue;
                    }
                    if (rebuild) {
                        if (off + n < max_ee) ee_pairs[off + n] = uvec2(e0, e1);
                    } else {
                        batch[nb] = e1;
                        nb++;
                        if (nb == PAIR_BATCH) {
                            flush_ee(e0, batch, nb);
                            nb = 0u;
                        }
                    }
                    n++;
                }
            }
        }
    }
    if (nb > 0u) flush_ee(e0, batch, nb);
    return n;
}

// After the queries: statistics, and the rebuild's dispatch sizes (0 unless a buffer overflowed).
// EE is enabled for this step only if its structures exist (the host makes them first).
void op_check() {
    uint s = bp_state(0u);
    bool has_ee = sim.ee_params.y != 0u;
    if (vt_table[s + S_RAN] != 0u) {
        vt_table[s + S_RAN] = 0u;
        vt_table[s + S_MAX_TOTAL] = max(vt_table[s + S_MAX_TOTAL], pair_counts[0]);
        vt_table[s + S_BROADPHASES] += 1u;
        vt_table[s + S_MAX_H] = max(vt_table[s + S_MAX_H], vt_table[s + S_H]);
        if (vt_table[s + S_H] > vt_table[s + S_HLIM]) vt_table[s + S_H_CAPPED] += 1u;
    }
    if (has_ee && ee_table[s + S_RAN] != 0u) {
        ee_table[s + S_RAN] = 0u;
        ee_table[s + S_MAX_TOTAL] = max(ee_table[s + S_MAX_TOTAL], pair_counts[1]);
        ee_table[s + S_BROADPHASES] += 1u;
        ee_table[s + S_MAX_H] = max(ee_table[s + S_MAX_H], ee_table[s + S_H]);
        if (ee_table[s + S_H] > ee_table[s + S_HLIM]) ee_table[s + S_H_CAPPED] += 1u;
    }
    uint vb = 0u, vq = 0u;
    if (pair_counts[0] > sim.max_vt_pairs) {
        vt_table[s + S_OVERFLOWS] += 1u;
        vt_table[s + S_KEPT] = 0u;
        vb = (sim.num_verts + SCAN_BLOCK - 1u) / SCAN_BLOCK;
        vq = (sim.num_verts + 63u) / 64u;
    }
    set_args(2u, vb);
    set_args(3u, vb);
    set_args(4u, vq);
    uint eb = 0u, eq = 0u;
    if (has_ee && pair_counts[1] > sim.ee_params.x) {
        ee_table[s + S_OVERFLOWS] += 1u;
        ee_table[s + S_KEPT] = 0u;
        eb = (sim.num_edges + SCAN_BLOCK - 1u) / SCAN_BLOCK;
        eq = (sim.num_edges + 63u) / 64u;
    }
    set_args(5u, eb);
    set_args(6u, eb);
    set_args(7u, eq);
}

// The pair counts the contact and Planar-DAT passes see: the total, or after a rebuild the
// pairs it kept.
void op_indirect() {
    uint s = bp_state(0u);
    uint vt = pair_counts[0];
    if (vt > sim.max_vt_pairs) vt = vt_table[s + S_KEPT];
    uint ee = pair_counts[1];
    if (sim.ee_params.y == 0u) ee = 0u;
    else if (ee > sim.ee_params.x) ee = ee_table[s + S_KEPT];
    pair_counts[0] = vt;
    pair_counts[1] = ee;
    set_args(0u, (vt + 63u) / 64u);
    set_args(1u, (ee + 63u) / 64u);
}

vec3 eval_contact_and_friction(
    float gap, vec3 normal, vec3 rel_disp,
    float radius, float stiffness, float mu_f, float eps
) {
    float pen = max(radius - gap, 0.0);
    if (pen <= 0.0) return vec3(0.0);
    float load = 3.0 * stiffness * pen * pen;
    vec3 g = -load * normal;
    vec3 u_t = rel_disp - dot(rel_disp, normal) * normal;
    float s = length(u_t);
    if (s > 1.0e-8 && mu_f > 0.0) {
        float dpsi = (s < eps) ? ((2.0 * s) / eps - (s * s) / (eps * eps)) : 1.0;
        g += (mu_f * load * dpsi / s) * u_t;
    }
    return g;
}

vec3 tri_closest_bary(vec3 a, vec3 b, vec3 c, vec3 p) {
    vec3 ab = b - a, ac = c - a, ap = p - a;
    float d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) return vec3(1.0, 0.0, 0.0);
    vec3 bp = p - b;
    float d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) return vec3(0.0, 1.0, 0.0);
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        float v = d1 / (d1 - d3);
        return vec3(1.0 - v, v, 0.0);
    }
    vec3 cp = p - c;
    float d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) return vec3(0.0, 0.0, 1.0);
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        float w = d2 / (d2 - d6);
        return vec3(1.0 - w, 0.0, w);
    }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return vec3(0.0, 1.0 - w, w);
    }
    float denom = 1.0 / max(va + vb + vc, 1.0e-12);
    float v = vb * denom, w = vc * denom;
    return vec3(1.0 - v - w, v, w);
}

vec2 seg_seg_closest(vec3 p1, vec3 q1, vec3 p2, vec3 q2) {
    vec3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
    float a = dot(d1, d1), e = dot(d2, d2), f = dot(d2, r);
    float s = 0.0, t = 0.0;
    if (a <= 1.0e-12 && e <= 1.0e-12) return vec2(0.0);
    if (a <= 1.0e-12) {
        t = clamp(f / e, 0.0, 1.0);
    } else {
        float c = dot(d1, r);
        if (e <= 1.0e-12) {
            s = clamp(-c / a, 0.0, 1.0);
        } else {
            float b = dot(d1, d2);
            float denom = a * e - b * b;
            if (denom > 1.0e-12) s = clamp((b * f - c * e) / denom, 0.0, 1.0);
            t = (b * s + f) / e;
            if (t < 0.0) { t = 0.0; s = clamp(-c / a, 0.0, 1.0); }
            else if (t > 1.0) { t = 1.0; s = clamp((b - c) / a, 0.0, 1.0); }
        }
    }
    return vec2(s, t);
}

void op_vt_grad(uint gid) {
    uint vt_n = min(pair_counts[0], sim.max_vt_pairs);
    if (gid >= vt_n) return;
    uvec2 pair = vt_pairs[gid];
    uint v_id = pair.x;
    uvec4 f = faces[pair.y];
    vec3 p = candidate[v_id].xyz;
    vec3 a = candidate[f.x].xyz, b = candidate[f.y].xyz, c = candidate[f.z].xyz;
    vec3 bary = tri_closest_bary(a, b, c, p);
    vec3 closest = bary.x * a + bary.y * b + bary.z * c;
    vec3 sep = p - closest;
    float dist = length(sep);
    if (dist >= sim.contact_r || dist <= 1.0e-8) return;
    vec3 normal = sep / dist;
    vec3 rel_u = (p - pos_curr[v_id].xyz)
               - bary.x * (a - pos_curr[f.x].xyz)
               - bary.y * (b - pos_curr[f.y].xyz)
               - bary.z * (c - pos_curr[f.z].xyz);
    float eps = max(sim.friction_eps * sim.dt, 1.0e-6);
    vec3 force = eval_contact_and_friction(dist, normal, rel_u, sim.contact_r, sim.contact_k, sim.friction, eps);
    add_grad_vec3(v_id, force);
    add_grad_vec3(f.x, -bary.x * force);
    add_grad_vec3(f.y, -bary.y * force);
    add_grad_vec3(f.z, -bary.z * force);
}

void op_ee_grad(uint gid) {
    uint ee_n = min(pair_counts[1], sim.ee_params.x);
    if (gid >= ee_n) return;
    uvec2 pair = ee_pairs[gid];
    uvec2 ea = edges[pair.x], eb = edges[pair.y];
    vec3 p1 = candidate[ea.x].xyz, q1 = candidate[ea.y].xyz;
    vec3 p2 = candidate[eb.x].xyz, q2 = candidate[eb.y].xyz;
    vec2 st = seg_seg_closest(p1, q1, p2, q2);
    float s = st.x, t = st.y;
    vec3 c1 = mix(p1, q1, s), c2 = mix(p2, q2, t);
    vec3 sep = c1 - c2;
    float dist = length(sep);
    if (dist >= sim.contact_r || dist <= 1.0e-8) return;
    vec3 normal = sep / dist;
    vec3 rel_u = (1.0 - s) * (p1 - pos_curr[ea.x].xyz) + s * (q1 - pos_curr[ea.y].xyz)
               - (1.0 - t) * (p2 - pos_curr[eb.x].xyz) - t * (q2 - pos_curr[eb.y].xyz);
    float eps = max(sim.friction_eps * sim.dt, 1.0e-6);
    vec3 force = eval_contact_and_friction(dist, normal, rel_u, sim.contact_r, sim.contact_k * 0.5, sim.friction, eps);
    add_grad_vec3(ea.x, (1.0 - s) * force);
    add_grad_vec3(ea.y, s * force);
    add_grad_vec3(eb.x, -(1.0 - t) * force);
    add_grad_vec3(eb.y, -t * force);
}

// Preserve the material-side ordering of stacked cloth layers. SDF projection
// can bypass Planar-DAT; unsigned penalty forces alone cannot restore a crossed layer.
void op_layer_project(uint v_id) {
    if (v_id >= sim.num_verts || candidate[v_id].w > 0.5) return;
    float layer = rest_pos[v_id].w;
    if (abs(layer - float(pc.a)) > 0.25) return;
    vec3 p = candidate[v_id].xyz;
    float radius = 2.0 * sim.query_radius;
    // Resolve stacked cloth along the shared support's outward direction. Using
    // folded triangle normals here can introduce alternating corrections and wrinkles.
    vec3 outward = vec3(0.0);
    if (sim.sphere_pos.w > 0.0 &&
        abs(length(p - sim.sphere_pos.xyz) - sim.sphere_pos.w) < 4.0 * sim.query_radius)
        outward = normalize(p - sim.sphere_pos.xyz);
    if (sim.box_pos.w > 0.5) {
        vec3 rel = p - sim.box_pos.xyz;
        vec3 lp = vec3(dot(rel, sim.box_rot0.xyz), dot(rel, sim.box_rot1.xyz), dot(rel, sim.box_rot2.xyz));
        vec3 q = abs(lp) - sim.box_half.xyz;
        float d = length(max(q, vec3(0.0))) + min(max(q.x, max(q.y, q.z)), 0.0);
        if (abs(d) < 4.0 * sim.query_radius) {
            vec3 n = vec3(0.0);
            if (q.x >= q.y && q.x >= q.z) n.x = lp.x >= 0.0 ? 1.0 : -1.0;
            else if (q.y >= q.z) n.y = lp.y >= 0.0 ? 1.0 : -1.0;
            else n.z = lp.z >= 0.0 ? 1.0 : -1.0;
            outward = n.x * sim.box_rot0.xyz + n.y * sim.box_rot1.xyz + n.z * sim.box_rot2.xyz;
        }
    }
    if (dot(outward, outward) < 0.5) return;
    float best_violation = 0.0;
    uint best_face = 0xffffffffu;
    vec3 correction = vec3(0.0);
    uint T = sim.hash_table_mask + 1u;
    float cell_size = bp_cell_size(0u);
    ivec3 c0 = bp_cell(p - vec3(cell_size + sim.query_radius), cell_size);
    ivec3 c1 = c0 + bp_window(c0, bp_cell(p + vec3(cell_size + sim.query_radius), cell_size));
    for (int z = c0.z; z <= c1.z; ++z)
    for (int y = c0.y; y <= c1.y; ++y)
    for (int x = c0.x; x <= c1.x; ++x) {
        ivec3 cell = ivec3(x, y, z);
        uint key = cell_key(cell), bucket = cell_bucket(cell);
        uint begin = min(vt_table[bucket], sim.num_faces);
        uint end = min(begin + vt_table[T + bucket], sim.num_faces);
        for (uint i = begin; i < end; ++i) {
            uvec4 r1 = vt_cells[2u * i + 1u];
            if (r1.w != key) continue;
            uvec4 bounds = vt_cells[2u * i];
            vec3 gap = max(max(uintBitsToFloat(bounds.xyz) - p,
                p - uintBitsToFloat(r1.xyz)), vec3(0.0));
            // The hash predates the bounded learned updates in this substep.
            if (dot(gap, gap) > 4.0 * radius * radius) continue;
            uint face_id = bounds.w;
            uvec4 f = faces[face_id];
            if (f.w != 0u || abs(rest_pos[f.x].w - (layer - 1.0)) > 0.25) continue;
            vec3 a = candidate[f.x].xyz, b = candidate[f.y].xyz, c = candidate[f.z].xyz;
            vec3 normal = cross(b - a, c - a);
            float normal_length = length(normal);
            float denominator = dot(normal, outward);
            if (normal_length < 1.0e-10 || abs(denominator) < 0.2 * normal_length) continue;
            float travel = dot(a - p, normal) / denominator;
            if (abs(travel) >= radius) continue;
            vec3 hit = p + outward * travel;
            vec3 bary = tri_closest_bary(a, b, c, hit);
            vec3 closest = bary.x * a + bary.y * b + bary.z * c;
            if (dot(hit - closest, hit - closest) > 1.0e-10) continue;
            float violation = sim.contact_r + travel;
            if (violation > best_violation || (violation == best_violation && violation > 0.0 && face_id < best_face)) {
                best_face = face_id;
                best_violation = violation;
                correction = outward * violation;
            }
        }
    }
    float distance = length(correction);
    if (distance > 0.425 * sim.query_radius) correction *= (0.425 * sim.query_radius) / distance;
    candidate[v_id].xyz = p + correction;
}

void main() {
    uint gid = gl_GlobalInvocationID.x;
    uint li = gl_LocalInvocationIndex;
    uint op = pc.op;
    if (op == BP_CLEAR) {
        op_clear(gid);
    } else if (op == BP_EXTENT) {
        op_extent(gid, li);
    } else if (op == BP_COUNT) {
        op_count(gid);
    } else if (op == BP_SCAN) {
        op_scan_blocks(gl_WorkGroupID.x, li);
    } else if (op == BP_SCAN_ADD) {
        op_scan_add(gl_WorkGroupID.x, li);
    } else if (op == BP_SCATTER) {
        op_scatter(gid);
    } else if (op == BP_QUERY_VT) {
        if (gid < sim.num_verts) vt_q[gid] = visit_vt(gid, false, 0u);
    } else if (op == BP_QUERY_EE) {
        if (sim.ee_params.y != 0u && gid < sim.num_edges) ee_q[gid] = visit_ee(gid, false, 0u);
    } else if (op == BP_CHECK) {
        if (gid == 0u) op_check();
    } else if (op == BP_REBUILD_VT) {
        if (gid < sim.num_verts) {
            uint n = vt_q[gid];
            uint off = vt_q[sim.num_verts + gid];
            if (n != 0u && off + n <= sim.max_vt_pairs) {
                visit_vt(gid, true, off);
                atomicMax(vt_table[bp_state(S_KEPT)], off + n);
            }
        }
    } else if (op == BP_REBUILD_EE) {
        if (sim.ee_params.y != 0u && gid < sim.num_edges) {
            uint n = ee_q[gid];
            uint off = ee_q[sim.num_edges + gid];
            if (n != 0u && off + n <= sim.ee_params.x) {
                visit_ee(gid, true, off);
                atomicMax(ee_table[bp_state(S_KEPT)], off + n);
            }
        }
    } else if (op == BP_INDIRECT) {
        if (gid == 0u) op_indirect();
    } else if (op == VT_GRAD) {
        op_vt_grad(gid);
    } else if (op == 14u) {
        op_layer_project(gid);
    } else if (op == EE_GRAD) {
        op_ee_grad(gid);
    }
}
