#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "clip.glsl"
layout(set=0,binding=0) uniform sampler2D source;
layout(location=0) out vec4 result;
void main() {
    ivec2 pixel = ivec2(surface_pixel() - pc.color.xy);
    result = texelFetch(source, pixel, 0) * pc.params.y * clip_coverage();
}
