#version 450
// Adapted from tinyNeDO f75915d6b3a58e9aceff3924bcd55795c2e20c84, Apache-2.0.

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

// Adds the fixed-point scatter sum (grad_fix_add in the cloth, tet, rod, rigid, voxel and contact
// shaders) to each vertex's own gradient term, after every scatter of the iteration: the port of
// grad_resolve in shaders/physics_grad.wgsl. One f32 addition per component in a fixed order, so
// the gradient does not depend on thread scheduling.
layout(push_constant) uniform ResolvePC {
    uint num_verts;
} pc;

layout(set = 0, binding = 0, std430) buffer GradU32Buf            { uint grad_u32[]; };  // 4 per vertex, f32 bits
layout(set = 0, binding = 1, std430) readonly buffer GradAccBuf   { uint grad_acc[]; };  // 8 per vertex

// The 64-bit fixed-point value (hi, lo) in units of 2^-32, as f32.
float grad_fix_to_f32(uint hi, uint lo) {
    bool neg = (hi & 0x80000000u) != 0u;
    uint h = hi;
    uint l = lo;
    if (neg) {
        h = ~hi + (lo == 0u ? 1u : 0u);
        l = 0u - lo;
    }
    float r = float(h) + float(l) * (1.0 / 4294967296.0);
    return neg ? -r : r;
}

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.num_verts) return;
    uint a = i * 8u;
    uint b = i * 4u;
    uint flags = grad_acc[a + 3u];
    for (uint c = 0u; c < 3u; ++c) {
        float s = grad_fix_to_f32(grad_acc[a + 4u + c], grad_acc[a + c]);
        float g = uintBitsToFloat(grad_u32[b + c]) + s;
        // A non-finite or too large contribution turns the gradient into NaN, as a float sum would.
        grad_u32[b + c] = flags != 0u ? 0x7fc00000u : floatBitsToUint(g);
    }
}
