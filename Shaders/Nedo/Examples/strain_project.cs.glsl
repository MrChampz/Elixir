#version 450
// Colored constraints share no vertices within a dispatch and need no float atomics.
layout(local_size_x = 64) in;
layout(push_constant) uniform StrainPC { uint start; uint count; } pc;
layout(set = 0, binding = 0, std430) readonly buffer RestPosBuf { vec4 rest_pos[]; };
layout(set = 0, binding = 1, std430) buffer CandidateBuf { vec4 candidate[]; };
layout(set = 0, binding = 2, std430) readonly buffer StrainEdges { uvec2 strain_edges[]; };
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.count) return;
    uvec2 edge = strain_edges[pc.start + i];
    vec4 a = candidate[edge.x], b = candidate[edge.y];
    float wa = a.w > 0.5 ? 0.0 : 1.0;
    float wb = b.w > 0.5 ? 0.0 : 1.0;
    vec3 delta = b.xyz - a.xyz;
    float length_now = length(delta);
    float limit = 1.05 * length(rest_pos[edge.y].xyz - rest_pos[edge.x].xyz);
    if (length_now <= limit || wa + wb < 0.5) return;
    vec3 correction = delta * ((length_now - limit) / (length_now * (wa + wb)));
    candidate[edge.x].xyz = a.xyz + wa * correction;
    candidate[edge.y].xyz = b.xyz - wb * correction;
}
