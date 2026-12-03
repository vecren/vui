#version 450
#extension GL_GOOGLE_include_directive : require
#include "effect.glsl"

layout(location = 0) in vec2 effect_uv;
layout(location = 0) out vec4 color;
layout(std140, set = 0, binding = 1) uniform MirrorParams {
    vec4 intensity;
} mirror_params;
layout(set = 0, binding = 2) uniform sampler2D input_texture;

vec4 sample_input(vec2 uv) {
    return texture(input_texture, vui_effect_clamp(0, vui_effect_uv(0, uv)));
}

void main() {
    vec2 mirror = vec2(1.0 - effect_uv.x, effect_uv.y);
    color = mix(sample_input(effect_uv), sample_input(mirror).bgra, mirror_params.intensity.x);
}
