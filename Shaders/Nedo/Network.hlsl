// Adapted from tinyNeDO (Apache-2.0), copyright 2026 wrong-nebula.
// See Elixir/Vendor/tinyNeDO/{LICENSE,NOTICE} and Docs/Nedo.md for provenance.
// FP32 HLSL adaptation of the width-32, three-level learned V-cycle.
#ifndef ELIXIR_NEDO_NETWORK_HLSL
#define ELIXIR_NEDO_NETWORK_HLSL
static const uint W = 32u;
static const uint HIDDEN = 64u;
static const uint WG_SIZE = 64u;
static const float NORM_EPS = 1.0e-5f;
static const float TINY_F32 = 1.17549435e-38f;
static const float MIN_LOG_SCALE = -11.5f;
static const float MAX_LOG_SCALE = 0.5f;
static const float POOL_SCALE = 4096.0f;

static const uint OFF_W1     = 0u;
static const uint OFF_B1     = 384u;
static const uint OFF_W2     = 416u;
static const uint OFF_B2     = 1440u;
static const uint OFF_GAMMA1 = 1472u;
static const uint OFF_BETA1  = 1504u;
static const uint S3_BASE    = 1536u;
static const uint S3_COUNT   = 6436u;
static const uint OFF_PROJ_W = 0u;
static const uint OFF_PROJ_B = 1024u;
static const uint OFF_W3     = 1056u;
static const uint OFF_B3     = 3104u;
static const uint OFF_W4     = 3168u;
static const uint OFF_B4     = 5216u;
static const uint OFF_D1_W   = 5248u;
static const uint OFF_D1_B   = 6272u;
static const uint OFF_D2_W   = 6304u;
static const uint OFF_D2_B   = 6432u;
static const uint OFF_S1_W   = 7972u;
static const uint OFF_S1_B   = 8996u;
static const uint OFF_S2_W   = 9028u;
static const uint OFF_S2_B   = 9156u;
static const uint OFF_WC1_W  = 9160u;
static const uint OFF_WC2_W  = 10216u;

struct NedoUniforms {
    uint num_verts;
    uint num_reduce_parts;
    uint num_clusters;
    uint num_supers;
};

[[vk::push_constant]] ConstantBuffer<NedoUniforms> u_nedo;
[[vk::binding(1, 0)]] StructuredBuffer<float> weights : register(t1, space0);
[[vk::binding(2, 0)]] StructuredBuffer<uint> csr_row_ptr : register(t2, space0);
[[vk::binding(3, 0)]] StructuredBuffer<uint> csr_neighbors : register(t3, space0);
[[vk::binding(4, 0)]] StructuredBuffer<uint> cluster_id : register(t4, space0);
[[vk::binding(5, 0)]] StructuredBuffer<float> cluster_inv_size : register(t5, space0);
[[vk::binding(6, 0)]] StructuredBuffer<uint> coarse_row_ptr : register(t6, space0);
[[vk::binding(7, 0)]] StructuredBuffer<uint> coarse_neighbors : register(t7, space0);

[[vk::binding(0, 1)]] StructuredBuffer<float4> grad_in : register(t0, space1);
[[vk::binding(1, 1)]] RWStructuredBuffer<float4> raw_grad : register(u1, space1);
[[vk::binding(2, 1)]] StructuredBuffer<float4> last_grad : register(t2, space1);
[[vk::binding(3, 1)]] StructuredBuffer<float4> last_update : register(t3, space1);
[[vk::binding(4, 1)]] RWStructuredBuffer<float4> log_scale : register(u4, space1);
[[vk::binding(5, 1)]] RWStructuredBuffer<float4> update_out : register(u5, space1);

[[vk::binding(0, 2)]] RWStructuredBuffer<float4> reduce_stats : register(u0, space2);
[[vk::binding(1, 2)]] RWStructuredBuffer<float> h0_buf : register(u1, space2);
[[vk::binding(2, 2)]] RWStructuredBuffer<float> v_buf : register(u2, space2);
[[vk::binding(3, 2)]] RWStructuredBuffer<float4> dir_buf : register(u3, space2);
[[vk::binding(4, 2)]] RWStructuredBuffer<int> pool_acc : register(u4, space2);
[[vk::binding(5, 2)]] RWStructuredBuffer<int> coarse_acc : register(u5, space2);
[[vk::binding(6, 2)]] RWStructuredBuffer<float> coarse_h : register(u6, space2);
[[vk::binding(7, 2)]] RWStructuredBuffer<float> coarse_out : register(u7, space2);

float safe_tanh(float x) { return tanh(clamp(x, -15.0f, 15.0f)); }
float soft_clip(float x) { return 10.0f * safe_tanh(x * 0.1f); }
float silu(float x) { return x / (1.0f + exp(-clamp(x, -20.0f, 20.0f))); }
float approx_erf(float x) {
    float s = x >= 0.0f ? 1.0f : -1.0f;
    float ax = abs(x);
    float t = 1.0f / (1.0f + 0.3275911f * ax);
    float poly = (((((1.061405429f * t - 1.453152027f) * t) + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t;
    return s * (1.0f - poly * exp(-ax * ax));
}
float gelu(float x) { return 0.5f * x * (1.0f + approx_erf(x * 0.7071067811865476f)); }

groupshared float gs_peak[64];
groupshared float gs_sq[64];
groupshared float gs_free[64];

[numthreads(64, 1, 1)]
void nedo_reduce(uint3 gid : SV_DispatchThreadID, uint3 lid : SV_GroupThreadID, uint3 wid : SV_GroupID) {
    uint i = gid.x;
    uint tid = lid.x;
    if (wid.x == 0u && tid < W) pool_acc[tid] = 0;
    uint c_tot = u_nedo.num_clusters * W;
    uint stride = max(u_nedo.num_reduce_parts * WG_SIZE, WG_SIZE);
    for (uint ci = i; ci < c_tot; ci += stride) coarse_acc[ci] = 0;

    float3 g = float3(0.0f, 0.0f, 0.0f);
    float is_free = 0.0f;
    if (i < u_nedo.num_verts) {
        float4 g4 = grad_in[i];
        if (g4.w < 0.5f) { g = g4.xyz; is_free = 1.0f; }
        raw_grad[i] = float4(g, g4.w);
    }

    float3 ag = abs(g);
    gs_peak[tid] = max(ag.x, max(ag.y, ag.z));
    gs_free[tid] = is_free;
    GroupMemoryBarrierWithGroupSync();

    for (uint s = 32u; s > 0u; s >>= 1u) {
        if (tid < s) {
            gs_peak[tid] = max(gs_peak[tid], gs_peak[tid + s]);
            gs_free[tid] += gs_free[tid + s];
        }
        GroupMemoryBarrierWithGroupSync();
    }

    float bp = gs_peak[0];
    float inv_p = bp > 0.0f ? (1.0f / bp) : 1.0f;
    float3 gs = g * inv_p;
    gs_sq[tid] = dot(gs, gs);
    GroupMemoryBarrierWithGroupSync();

    for (uint s = 32u; s > 0u; s >>= 1u) {
        if (tid < s) gs_sq[tid] += gs_sq[tid + s];
        GroupMemoryBarrierWithGroupSync();
    }
    if (tid == 0u) reduce_stats[wid.x] = float4(bp, gs_sq[0], gs_free[0], 0.0f);
}

groupshared float gs_s1[1536];
groupshared float gs_rms;

// Reserve reduce_stats[num_reduce_parts] for the scale shared by all encoder groups.
[numthreads(64, 1, 1)]
void nedo_normalize(uint3 lid : SV_GroupThreadID) {
    uint tid = lid.x;
    float peak = 0.0f, freeCount = 0.0f;
    for (uint p = tid; p < u_nedo.num_reduce_parts; p += WG_SIZE) {
        float4 stats = reduce_stats[p];
        peak = max(peak, stats.x);
        freeCount += stats.z;
    }
    gs_peak[tid] = peak;
    gs_free[tid] = freeCount;
    GroupMemoryBarrierWithGroupSync();
    for (uint offset = WG_SIZE / 2u; offset > 0u; offset >>= 1u) {
        if (tid < offset) {
            gs_peak[tid] = max(gs_peak[tid], gs_peak[tid + offset]);
            gs_free[tid] += gs_free[tid + offset];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    peak = gs_peak[0];
    float inversePeak = peak > 0.0f ? 1.0f / peak : 1.0f;
    float square = 0.0f;
    for (uint p = tid; p < u_nedo.num_reduce_parts; p += WG_SIZE) {
        float4 stats = reduce_stats[p];
        float ratio = stats.x * inversePeak;
        square += stats.y * (ratio * ratio);
    }
    gs_sq[tid] = square;
    GroupMemoryBarrierWithGroupSync();
    for (uint offset = WG_SIZE / 2u; offset > 0u; offset >>= 1u) {
        if (tid < offset) gs_sq[tid] += gs_sq[tid + offset];
        GroupMemoryBarrierWithGroupSync();
    }
    if (tid == 0u) {
        float meanSquare = gs_sq[0] / max(3.0f * gs_free[0], 1.0f);
        float rms = max(peak * sqrt(max(meanSquare, TINY_F32)), TINY_F32);
        reduce_stats[u_nedo.num_reduce_parts] = float4(rms, 0, 0, 0);
    }
}

[numthreads(64, 1, 1)]
void nedo_encode(uint3 gid : SV_DispatchThreadID, uint3 lid : SV_GroupThreadID) {
    uint tid = lid.x, i = gid.x;
    for (uint idx = tid; idx < 1536u; idx += WG_SIZE) gs_s1[idx] = weights[idx];
    if (tid == 0u) {
        gs_rms = reduce_stats[u_nedo.num_reduce_parts].x;
    }
    GroupMemoryBarrierWithGroupSync();
    if (i >= u_nedo.num_verts) return;

    float inv_rms = 1.0f / gs_rms;
    float4 rg = raw_grad[i];
    bool is_free = rg.w < 0.5f;
    float3 lg = is_free ? last_grad[i].xyz : float3(0.0f, 0.0f, 0.0f);
    float3 lu = is_free ? last_update[i].xyz : float3(0.0f, 0.0f, 0.0f);
    float3 inv_scale = 1.0f / max(exp(log_scale[0].xyz), float3(TINY_F32, TINY_F32, TINY_F32));

    float f[9];
    f[0] = soft_clip(rg.x * inv_rms); f[1] = soft_clip(rg.y * inv_rms); f[2] = soft_clip(rg.z * inv_rms);
    f[3] = soft_clip(lg.x * inv_rms); f[4] = soft_clip(lg.y * inv_rms); f[5] = soft_clip(lg.z * inv_rms);
    f[6] = soft_clip(lu.x * inv_scale.x); f[7] = soft_clip(lu.y * inv_scale.y); f[8] = soft_clip(lu.z * inv_scale.z);

    float h1[32];
    for (uint o = 0u; o < W; ++o) {
        float acc = float(gs_s1[OFF_B1 + o]);
        for (uint k = 0u; k < 9u; ++k) acc += f[k] * float(gs_s1[OFF_W1 + k * W + o]);
        h1[o] = silu(acc);
    }
    float h0[32];
    float mean = 0.0f;
    for (uint o = 0u; o < W; ++o) {
        float acc = float(gs_s1[OFF_B2 + o]);
        for (uint k = 0u; k < W; ++k) acc += h1[k] * float(gs_s1[OFF_W2 + k * W + o]);
        h0[o] = acc; mean += acc;
    }
    mean *= (1.0f / 32.0f);
    float vs = 0.0f;
    for (uint o = 0u; o < W; ++o) { float d = h0[o] - mean; vs += d * d; }
    float istd = rsqrt(vs * (1.0f / 32.0f) + NORM_EPS);

    uint base = i * W;
    for (uint o = 0u; o < W; ++o) {
        h0_buf[base + o] = h0[o];
        v_buf[base + o] = (h0[o] - mean) * istd * float(gs_s1[OFF_GAMMA1 + o]) + float(gs_s1[OFF_BETA1 + o]);
    }
}

[numthreads(64, 1, 1)]
void nedo_restrict(uint3 gid : SV_DispatchThreadID) {
    uint i = gid.x;
    if (i >= u_nedo.num_verts) return;
    uint vb = i * W, cb = cluster_id[i] * W;
    for (uint o = 0u; o < W; ++o) {
        int val = int(round(v_buf[vb + o] * POOL_SCALE));
        InterlockedAdd(coarse_acc[cb + o], val);
    }
}

groupshared float gs_wc[1056];

[numthreads(64, 1, 1)]
void nedo_coarse1(uint3 gid : SV_DispatchThreadID, uint3 lid : SV_GroupThreadID) {
    for (uint idx = lid.x; idx < 1056u; idx += WG_SIZE) gs_wc[idx] = weights[OFF_WC1_W + idx];
    GroupMemoryBarrierWithGroupSync();
    uint c = gid.x;
    if (c >= u_nedo.num_clusters) return;
    uint st = coarse_row_ptr[c], en = coarse_row_ptr[c + 1u];
    float inv_d = 1.0f / float(max(en - st, 1u));
    float cm[32];
    for (uint o = 0u; o < W; ++o) cm[o] = 0.0f;
    for (uint e = st; e < en; ++e) {
        uint nb = coarse_neighbors[e];
        float sc = cluster_inv_size[nb] / POOL_SCALE;
        uint nbb = nb * W;
        for (uint o = 0u; o < W; ++o) cm[o] += float(coarse_acc[nbb + o]) * sc;
    }
    for (uint o = 0u; o < W; ++o) cm[o] *= inv_d;
    uint ob = c * W;
    for (uint o = 0u; o < W; ++o) {
        float acc = float(gs_wc[1024u + o]);
        for (uint k = 0u; k < W; ++k) acc += cm[k] * float(gs_wc[k * W + o]);
        coarse_h[ob + o] = silu(acc);
    }
}

[numthreads(64, 1, 1)]
void nedo_coarse2(uint3 gid : SV_DispatchThreadID, uint3 lid : SV_GroupThreadID) {
    for (uint idx = lid.x; idx < 1056u; idx += WG_SIZE) gs_wc[idx] = weights[OFF_WC2_W + idx];
    GroupMemoryBarrierWithGroupSync();
    uint c = gid.x;
    if (c >= u_nedo.num_clusters) return;
    uint st = coarse_row_ptr[c], en = coarse_row_ptr[c + 1u];
    float inv_d = 1.0f / float(max(en - st, 1u));
    float cm[32];
    for (uint o = 0u; o < W; ++o) cm[o] = 0.0f;
    for (uint e = st; e < en; ++e) {
        uint nbb = coarse_neighbors[e] * W;
        for (uint o = 0u; o < W; ++o) cm[o] += coarse_h[nbb + o];
    }
    for (uint o = 0u; o < W; ++o) cm[o] *= inv_d;
    uint ob = c * W;
    for (uint o = 0u; o < W; ++o) {
        float acc = float(gs_wc[1024u + o]);
        for (uint k = 0u; k < W; ++k) acc += cm[k] * float(gs_wc[k * W + o]);
        coarse_out[ob + o] = acc;
    }
}

[numthreads(64, 1, 1)]
void nedo_prolong(uint3 gid : SV_DispatchThreadID) {
    uint i = gid.x;
    if (i >= u_nedo.num_verts) return;
    uint vb = i * W, cb = cluster_id[i] * W;
    for (uint o = 0u; o < W; ++o) h0_buf[vb + o] += coarse_out[cb + o];
}

groupshared float gs_s3[6436];
// Reuse each weight tile across 256 vertices without exceeding 32 KiB of shared memory.
static const uint UPDATE_GROUP_SIZE = 256u;
groupshared float gs_pool[UPDATE_GROUP_SIZE * 4u];

[numthreads(UPDATE_GROUP_SIZE, 1, 1)]
void nedo_update(uint3 gid : SV_DispatchThreadID, uint3 lid : SV_GroupThreadID) {
    uint i = gid.x, tid = lid.x;
    for (uint idx = tid; idx < S3_COUNT; idx += UPDATE_GROUP_SIZE) gs_s3[idx] = weights[S3_BASE + idx];
    GroupMemoryBarrierWithGroupSync();

    float h_ln[32];
    for (uint c = 0u; c < W; ++c) h_ln[c] = 0.0f;

    if (i < u_nedo.num_verts) {
        uint st = csr_row_ptr[i], en = csr_row_ptr[i + 1u];
        float inv_d = 1.0f / float(max(en - st, 1u));
        float m[32];
        for (uint c = 0u; c < W; ++c) m[c] = 0.0f;
        for (uint e = st; e < en; ++e) {
            uint nbb = csr_neighbors[e] * W;
            for (uint c = 0u; c < W; ++c) m[c] += v_buf[nbb + c];
        }
        for (uint c = 0u; c < W; ++c) m[c] *= inv_d;

        uint base = i * W;
        float r[32];
        float rm = 0.0f;
        for (uint o = 0u; o < W; ++o) {
            float acc = h0_buf[base + o] + float(gs_s3[OFF_PROJ_B + o]);
            for (uint k = 0u; k < W; ++k) acc += m[k] * float(gs_s3[OFF_PROJ_W + k * W + o]);
            r[o] = acc; rm += acc;
        }
        rm *= (1.0f / 32.0f);
        float rv = 0.0f;
        for (uint o = 0u; o < W; ++o) { float d = r[o] - rm; rv += d * d; }
        float ris = rsqrt(rv * (1.0f / 32.0f) + NORM_EPS);
        float r_ln[32];
        for (uint o = 0u; o < W; ++o) r_ln[o] = (r[o] - rm) * ris;

        float mid[64];
        for (uint o = 0u; o < HIDDEN; ++o) {
            float acc = float(gs_s3[OFF_B3 + o]);
            for (uint k = 0u; k < W; ++k) acc += r_ln[k] * float(gs_s3[OFF_W3 + k * HIDDEN + o]);
            mid[o] = gelu(acc);
        }

        float ho[32];
        float hm = 0.0f;
        for (uint o = 0u; o < W; ++o) {
            float acc = r[o] + float(gs_s3[OFF_B4 + o]);
            for (uint k = 0u; k < HIDDEN; ++k) acc += mid[k] * float(gs_s3[OFF_W4 + k * W + o]);
            ho[o] = acc; hm += acc;
        }
        hm *= (1.0f / 32.0f);
        float hv = 0.0f;
        for (uint o = 0u; o < W; ++o) { float d = ho[o] - hm; hv += d * d; }
        float his = rsqrt(hv * (1.0f / 32.0f) + NORM_EPS);
        for (uint o = 0u; o < W; ++o) h_ln[o] = (ho[o] - hm) * his;

        float dh[32];
        for (uint o = 0u; o < W; ++o) {
            float acc = float(gs_s3[OFF_D1_B + o]);
            for (uint k = 0u; k < W; ++k) acc += h_ln[k] * float(gs_s3[OFF_D1_W + k * W + o]);
            dh[o] = silu(acc);
        }
        float3 d3 = float3(float(gs_s3[OFF_D2_B]), float(gs_s3[OFF_D2_B + 1u]), float(gs_s3[OFF_D2_B + 2u]));
        for (uint k = 0u; k < W; ++k) {
            uint row = OFF_D2_W + k * 4u;
            d3.x += dh[k] * float(gs_s3[row]);
            d3.y += dh[k] * float(gs_s3[row + 1u]);
            d3.z += dh[k] * float(gs_s3[row + 2u]);
        }
        dir_buf[i] = float4(safe_tanh(d3.x), safe_tanh(d3.y), safe_tanh(d3.z), 1.0f);
    }

    // Preserve the original 64-vertex sums and rounding within each larger workgroup.
    for (uint wave = 0u; wave < 8u; ++wave) {
        uint c0 = wave * 4u, pb = tid * 4u;
        for (uint j = 0u; j < 4u; ++j) gs_pool[pb + j] = h_ln[c0 + j];
        GroupMemoryBarrierWithGroupSync();
        if (tid < UPDATE_GROUP_SIZE / WG_SIZE * 4u) {
            uint batch = tid / 4u, channel = tid % 4u;
            float sum = 0.0f;
            for (uint t = 0u; t < WG_SIZE; ++t)
                sum += gs_pool[(batch * WG_SIZE + t) * 4u + channel];
            InterlockedAdd(pool_acc[c0 + channel], int(round(sum * POOL_SCALE)));
        }
        GroupMemoryBarrierWithGroupSync();
    }
}

groupshared float3 gs_next_scale;

[numthreads(64, 1, 1)]
void nedo_finish(uint3 gid : SV_DispatchThreadID, uint3 lid : SV_GroupThreadID, uint3 wid : SV_GroupID) {
    uint tid = lid.x, i = gid.x;
    if (tid == 0u) {
        float inv_n = 1.0f / (POOL_SCALE * float(max(u_nedo.num_verts, 1u)));
        float pooled[32];
        for (uint c = 0u; c < W; ++c) pooled[c] = float(pool_acc[c]) * inv_n;
        float sh[32];
        for (uint o = 0u; o < W; ++o) {
            float acc = float(weights[OFF_S1_B + o]);
            for (uint k = 0u; k < W; ++k) acc += pooled[k] * float(weights[OFF_S1_W + k * W + o]);
            sh[o] = silu(acc);
        }
        float3 z = float3(float(weights[OFF_S2_B]), float(weights[OFF_S2_B + 1u]), float(weights[OFF_S2_B + 2u]));
        for (uint k = 0u; k < W; ++k) {
            uint row = OFF_S2_W + k * 4u;
            z.x += sh[k] * float(weights[row]);
            z.y += sh[k] * float(weights[row + 1u]);
            z.z += sh[k] * float(weights[row + 2u]);
        }
        float3 ctrl = float3(2.0f * safe_tanh(z.x * 0.5f) - 1.0f,
                             2.0f * safe_tanh(z.y * 0.5f) - 1.0f,
                             2.0f * safe_tanh(z.z * 0.5f) - 1.0f);
        float3 next_ls = clamp(log_scale[0].xyz + ctrl, float3(MIN_LOG_SCALE, MIN_LOG_SCALE, MIN_LOG_SCALE),
                               float3(MAX_LOG_SCALE, MAX_LOG_SCALE, MAX_LOG_SCALE));
        if (wid.x == 0u) log_scale[1] = float4(next_ls, 0.0f);
        gs_next_scale = exp(next_ls);
    }
    GroupMemoryBarrierWithGroupSync();
    if (i < u_nedo.num_verts) {
        float fm = raw_grad[i].w < 0.5f ? 1.0f : 0.0f;
        float4 d = dir_buf[i];
        update_out[i] = float4(gs_next_scale * d.xyz * fm, fm);
    }
}

static const uint OFF_WS1_W = 11272u;
static const uint OFF_WS2_W = 12328u;
[[vk::binding(0, 3)]] StructuredBuffer<uint> super_id;
[[vk::binding(1, 3)]] StructuredBuffer<float> super_inv_size;
[[vk::binding(2, 3)]] StructuredBuffer<uint> super_row_ptr;
[[vk::binding(3, 3)]] StructuredBuffer<uint> super_neighbors;
[[vk::binding(4, 3)]] RWStructuredBuffer<int> super_acc;
[[vk::binding(5, 3)]] RWStructuredBuffer<float> super_h;
[[vk::binding(6, 3)]] RWStructuredBuffer<float> super_out;
float ReadWeight(uint index) { return weights[index]; }
[numthreads(64, 1, 1)]
void super_clear(uint3 gid : SV_DispatchThreadID) {
    uint i = gid.x;
    if (i < u_nedo.num_supers * W) {
        super_acc[i] = 0;
    }
}

[numthreads(64, 1, 1)]
void super_restrict(uint3 gid : SV_DispatchThreadID) {
    uint c = gid.x;
    if (c >= u_nedo.num_clusters) return;
    uint cb = c * W;
    uint sb = super_id[c] * W;
    for (uint o = 0u; o < W; ++o) {
        InterlockedAdd(super_acc[sb + o], int(round(coarse_h[cb + o] * POOL_SCALE)));
    }
}

[numthreads(64, 1, 1)]
void super_hop1(uint3 gid : SV_DispatchThreadID) {
    uint s = gid.x;
    if (s >= u_nedo.num_supers) return;
    uint st = super_row_ptr[s];
    uint en = super_row_ptr[s + 1u];
    float inv_d = 1.0 / float(max(en - st, 1u));
    float sm[32];
    for (uint o = 0u; o < W; ++o) sm[o] = 0.0;
    for (uint e = st; e < en; ++e) {
        uint nb = super_neighbors[e];
        float sc = super_inv_size[nb] / POOL_SCALE;
        uint nbb = nb * W;
        for (uint o = 0u; o < W; ++o) {
            sm[o] += float(super_acc[nbb + o]) * sc;
        }
    }
    for (uint o = 0u; o < W; ++o) sm[o] *= inv_d;

    uint ob = s * W;
    for (uint o = 0u; o < W; ++o) {
        float acc = ReadWeight(OFF_WS1_W + 1024u + o);
        for (uint k = 0u; k < W; ++k) {
            acc += sm[k] * ReadWeight(OFF_WS1_W + k * W + o);
        }
        super_h[ob + o] = silu(acc);
    }
}

[numthreads(64, 1, 1)]
void super_hop2(uint3 gid : SV_DispatchThreadID) {
    uint s = gid.x;
    if (s >= u_nedo.num_supers) return;
    uint st = super_row_ptr[s];
    uint en = super_row_ptr[s + 1u];
    float inv_d = 1.0 / float(max(en - st, 1u));
    float sm[32];
    for (uint o = 0u; o < W; ++o) sm[o] = 0.0;
    for (uint e = st; e < en; ++e) {
        uint nbb = super_neighbors[e] * W;
        for (uint o = 0u; o < W; ++o) sm[o] += super_h[nbb + o];
    }
    for (uint o = 0u; o < W; ++o) sm[o] *= inv_d;

    uint ob = s * W;
    for (uint o = 0u; o < W; ++o) {
        float acc = ReadWeight(OFF_WS2_W + 1024u + o);
        for (uint k = 0u; k < W; ++k) {
            acc += sm[k] * ReadWeight(OFF_WS2_W + k * W + o);
        }
        super_out[ob + o] = acc;
    }
}

[numthreads(64, 1, 1)]
void super_prolong(uint3 gid : SV_DispatchThreadID) {
    uint c = gid.x;
    if (c >= u_nedo.num_clusters) return;
    uint cb = c * W;
    uint sb = super_id[c] * W;
    for (uint o = 0u; o < W; ++o) {
        coarse_h[cb + o] += super_out[sb + o];
    }
}

#endif
