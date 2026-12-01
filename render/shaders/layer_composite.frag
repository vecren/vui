#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "clip.glsl"
#include "srgb.glsl"
#include "blend.glsl"

layout(set=0,binding=0) uniform sampler2D layer_image;
layout(set=0,binding=3) uniform sampler2D backdrop_image;
layout(set=0,binding=6) uniform sampler2D mask_image;
layout(location=0) out vec4 result;

void main() {
    float coverage = clip_coverage();
    if (coverage == 0) discard;
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 layer = texelFetch(layer_image, pixel, 0);
    uint mask_mode = uint(pc.uv.x);
    if (mask_mode != 0) {
        vec4 mask = texelFetch(mask_image, pixel, 0);
        float alpha = mask.a;
        if (mask_mode == 2 && alpha > 0) {
            alpha *= dot(linear_to_srgb(straight_rgb(mask)), vec3(.2125, .7154, .0721));
        }
        layer *= alpha;
    }
    layer *= pc.params.y * coverage;
    if (layer.a == 0) discard;
    uint mode = uint(pc.params.x);
    result = mode == 0 ? layer : blend_over(texelFetch(backdrop_image, pixel, 0), layer, mode);
}
