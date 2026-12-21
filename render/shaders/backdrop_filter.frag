#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "srgb.glsl"
layout(set=0,binding=0) uniform sampler2D source_image;
layout(location=0) out vec4 result;

vec4 sample_blur(vec2 uv) {
    if (pc.uv.z != 0.0) uv = 1.0 - abs(mod(uv, 2.0) - 1.0);
    vec4 c = texture(source_image, uv);
    return pc.uv.w != 0.0 ? encode_premultiplied(c) : c;
}

vec4 finish_blur(vec4 c) {
    return pc.uv.w != 0.0 ? decode_premultiplied(c) : c;
}

void main() {
    int radius = int(pc.color.w);
    if (pc.params.y == 1) {
        result = texelFetch(source_image, ivec2(gl_FragCoord.xy + pc.uv.xy), 0);
        return;
    }
    vec2 extent = vec2(textureSize(source_image, 0));
    if (pc.params.y == 2) {
        vec2 position = pc.uv.xy + gl_FragCoord.xy * pc.uv.zw;
        vec2 coverage = clamp(min(position + 0.5, extent + 0.5 - position), 0.0, 1.0);
        result = texture(source_image, position / extent) * (coverage.x * coverage.y);
        return;
    }
    vec2 pixel_size = 1.0 / extent;
    vec2 center = gl_FragCoord.xy * pc.uv.xy * pixel_size;
    if (radius == 0) {
        result = texture(source_image, center);
        return;
    }
    vec2 axis = pc.color.xy * pixel_size;
    // At two image widths the first harmonic of the mirrored input is below 3e-9.
    if (pc.uv.z != 0.0 && pc.color.z * length(axis) >= 2.0) {
        int count = clamp(int(round(1.0 / length(axis))), 1, 512);
        vec4 average = vec4(0);
        for (int i = 0; i < count; ++i) {
            float t = (float(i) + 0.5) / float(count);
            average += sample_blur(axis.x == 0.0 ? vec2(center.x, t) : vec2(t, center.y));
        }
        result = finish_blur(average / float(count));
        return;
    }
    float ratio = exp(-0.5 / (pc.color.z * pc.color.z));
    float decay = ratio * ratio;
    float weight = 1;
    float sum = 1;
    vec4 color = sample_blur(center);
    for (int tap = 1; tap <= radius; ++tap) {
        weight *= ratio;
        ratio *= decay;
        vec2 delta = float(tap) * axis;
        color += weight * (sample_blur(center + delta) + sample_blur(center - delta));
        sum += 2 * weight;
    }
    result = finish_blur(color / sum);
}
