#version 450
// Adapted from tinyNeDO f75915d6b3a58e9aceff3924bcd55795c2e20c84, Apache-2.0.

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std140) uniform DatParams {
    uint num_verts;
    uint num_faces;
    float dt;
    float gamma;
    float safe_radius;
    float sphere_r;
    float floor_y;
    uint num_capsules;
    vec4 sphere_pos;
} dat;

layout(set = 0, binding = 1, std430) buffer PosCurrBuf           { vec4 pos_curr[]; };
layout(set = 0, binding = 2, std430) buffer VelCurrBuf           { vec4 vel_curr[]; };
layout(set = 0, binding = 3, std430) readonly buffer CandidateBuf { vec4 candidate[]; };

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= dat.num_verts) return;
    vec4 prev = pos_curr[i];
    vec4 next = candidate[i];
    vec3 v_new = (next.xyz - prev.xyz) / dat.dt;
    pos_curr[i] = vec4(next.xyz, prev.w);
    vel_curr[i] = vec4(v_new, vel_curr[i].w);
}
