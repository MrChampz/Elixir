#version 450
// Adapted from tinyNeDO f75915d6b3a58e9aceff3924bcd55795c2e20c84, Apache-2.0.

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(push_constant) uniform TearPC {
    uint op; // 0 = cloth_plastic_and_tear, 1 = cloth_tear_hinges
    uint _p0;
    uint _p1;
    uint _p2;
} pc;

layout(set = 0, binding = 0) uniform TearParams {
    uint num_faces;
    uint num_hinges;
    uint enable_tear;
    uint enable_plastic;
    float yield_thresh;
    float yield_rate;
    float tear_thresh;
    float min_dm_scale;
} tearParams;

layout(set = 0, binding = 1, std430) readonly buffer PosCurrBuf   { vec4 pos_curr[]; };
layout(set = 0, binding = 2, std430) buffer FacesBuf              { uvec4 faces[]; };
layout(set = 0, binding = 3, std430) buffer FaceDmBuf             { vec4 face_dm_area[]; };
layout(set = 0, binding = 4, std430) buffer FaceAreaBuf           { float face_area[]; };
layout(set = 0, binding = 5, std430) readonly buffer HingesBuf    { uvec4 hinges[]; };
layout(set = 0, binding = 6, std430) buffer HingeWeightBuf        { float hinge_weight[]; };

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (pc.op == 0u) {
        if (idx >= tearParams.num_faces) return;
        float area = face_area[idx];
        if (area <= 0.0) return;

        uvec4 f = faces[idx];
        vec3 x0 = pos_curr[f.x].xyz;
        vec3 a = pos_curr[f.y].xyz - x0;
        vec3 b = pos_curr[f.z].xyz - x0;
        vec4 dm = face_dm_area[idx];
        vec3 f0 = a * dm.x + b * dm.y;
        vec3 f1 = a * dm.z + b * dm.w;
        float max_stretch = max(length(f0), length(f1));

        if (tearParams.enable_tear != 0u && max_stretch > tearParams.tear_thresh) {
            face_area[idx] = 0.0;
            faces[idx].w = 1u;
            return;
        }
        if (tearParams.enable_plastic != 0u && max_stretch > tearParams.yield_thresh) {
            float excess = max_stretch - tearParams.yield_thresh;
            float relax = 1.0 / (1.0 + tearParams.yield_rate * excess);
            vec4 dm_next = dm * relax;
            if (length(dm_next.xy) > tearParams.min_dm_scale && length(dm_next.zw) > tearParams.min_dm_scale) {
                face_dm_area[idx] = dm_next;
            }
        }
    } else {
        if (tearParams.enable_tear == 0u || idx >= tearParams.num_hinges) return;
        if (hinge_weight[idx] <= 0.0) return;
        uvec4 h = hinges[idx];
        float e_len = length(pos_curr[h.w].xyz - pos_curr[h.z].xyz);
        float opp_len = length(pos_curr[h.y].xyz - pos_curr[h.x].xyz);
        if (opp_len > e_len * 2.8) {
            hinge_weight[idx] = 0.0;
        }
    }
}
