#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "clip.glsl"
layout(set=0,binding=0) uniform sampler2D source;
layout(location=0) in vec2 local;
layout(location=0) out vec4 result;
void main() {
    vec4 color;
    if (pc.color.z != 0) {
        vec2 pixel = local * vec2(pc.row0.w, pc.row1.w) - pc.color.xy;
        color = textureLod(source, pixel / vec2(textureSize(source, 0)), 0);
    } else {
        color = texelFetch(source, ivec2(surface_pixel() - pc.color.xy), 0);
    }
    if (pc.color.w != 0) {
        // The bitmap target is cleared and its sRGB attachment encodes linear RGB.
        result = color.a > 0 ? vec4(color.rgb / color.a, color.a) : vec4(0);
        return;
    }
    result = color * pc.params.y * clip_coverage();
}
