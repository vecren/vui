#version 450
#extension GL_GOOGLE_include_directive : require
#define VUI_VERTEX
#include "common.glsl"

layout(std430,set=0,binding=4) readonly buffer MeshVertices { vec2 vertices[]; };

void main() {
    instance_index = gl_InstanceIndex;
    const vec2 scale = vec2(pc.row0.w, pc.row1.w);
    const vec2 origin = vec2(pc.row0.z, pc.row1.z);
    const vec2 position = vertices[gl_VertexIndex] / scale + origin;
    gl_Position = vec4(position / pc.surface.xy * 2 - 1, 0, 1);
}
