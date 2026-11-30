#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "clip.glsl"
#include "gradient.glsl"

layout(std430,set=0,binding=4) readonly buffer PathEdges { vec4 edges[]; };
layout(location=0) out vec4 result;

float path_coverage() {
    const vec4 offsets = vec4(-0.375, -0.125, 0.125, 0.375);
    const vec4 xs = gl_FragCoord.x + offsets;
    const uint first = uint(pc.params.x), end = first + uint(pc.params.y);
    const bool even_odd = pc.image_edges != 0;
    uint covered = 0;
    for (int row = 0; row < 4; ++row) {
        const float y = gl_FragCoord.y + offsets[row];
        ivec4 winding = ivec4(0);
        for (uint edge_index = first; edge_index < end; ++edge_index) {
            const vec4 edge = edges[edge_index];
            const bool down = edge.y <= y && y < edge.w;
            const bool up = edge.w <= y && y < edge.y;
            if (down || up) {
                const float x = mix(edge.x, edge.z, (y - edge.y) / (edge.w - edge.y));
                winding += ivec4(lessThan(xs, vec4(x))) * (down ? 1 : -1);
            }
        }
        for (int col = 0; col < 4; ++col) {
            if (even_odd ? (winding[col] & 1) != 0 : winding[col] != 0)
                ++covered;
        }
    }
    return float(covered) / 16;
}

void main() {
    const float clip = clip_coverage();
    result = clip > 0 ? gradient_color() * (clip * path_coverage()) : vec4(0);
}
