#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "clip.glsl"
#include "gradient.glsl"

layout(location=0) out vec4 result;

void main() {
    const float clip = clip_coverage();
    result = clip > 0 ? gradient_color() * clip : vec4(0);
}
