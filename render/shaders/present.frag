#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "clip.glsl"
#include "srgb.glsl"
layout(set=0,binding=0) uniform sampler2D source;
layout(location=0) in vec2 local;
layout(location=0) out vec4 result;

void main() {
    float mask = clip_coverage();
    vec4 color = texture(source, local / pc.surface.xy);
    float alpha = color.a * mask;
    if (alpha == 1) {
        result = color;
    } else if (alpha == 0) {
        result = vec4(0);
    } else {
        // The compositor expects premultiplied sRGB bytes. The attachment encodes RGB on write.
        vec3 rgb = linear_to_srgb(clamp(color.rgb / color.a, 0, 1)) * alpha;
        result = vec4(srgb_to_linear(rgb), alpha);
    }
}
