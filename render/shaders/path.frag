#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "clip.glsl"
#include "gradient.glsl"

layout(location=0) out vec4 result;

void main() {
    uint mask = all_path_samples;
    const float clip = clip_coverage(mask);
    if (clip > 0 && mask != 0) {
        mask &= path_mask(uint(pc.params.x), pc.image_edges != 0);
        result = mask == 0 ? vec4(0) : gradient_color() * (clip * path_coverage(mask));
    } else {
        result = vec4(0);
    }
}
