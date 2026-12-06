#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "clip.glsl"
#include "srgb.glsl"
layout(set=0,binding=0) uniform sampler2D source;
layout(location=0) in vec2 local;
layout(location=0) out vec4 result;
void main() {
    vec2 uv = pc.uv.xy + (local - pc.rect.xy) / pc.rect.zw * pc.uv.zw;
    float coverage = texture(source, uv).r;
    if (pc.radial.x >= 0.0 && coverage > 0.0 && coverage < 1.0) {
        float ink = pc.radial.x;
        float backdrop = 1.0 - ink;
        float encoded_coverage = 1.0 - pow(1.0 - coverage, 1.0 + 1.2 * ink);
        coverage = encoded_coverage;
        if (abs(ink - backdrop) >= 1.0 / 256.0) {
            // Recover the alpha needed to produce the estimated blend in linear light.
            float blended = srgb_to_linear(vec3(mix(backdrop, ink, encoded_coverage))).r;
            coverage = clamp((blended - pc.radial.y) / pc.radial.z, 0.0, 1.0);
        }
    }
    result = pc.color * coverage * clip_coverage();
}
