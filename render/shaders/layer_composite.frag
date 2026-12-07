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
    vec2 pixel = surface_pixel();
    vec4 layer = texelFetch(layer_image, ivec2(pixel - pc.radial.xy), 0);
    uint mask_mode = uint(pc.uv.x);
    if (mask_mode != 0) {
        vec4 mask = texelFetch(mask_image, ivec2(pixel - pc.radial.zw), 0);
        float alpha = mask.a;
        if (mask_mode == 2 && alpha > 0) {
            vec3 rgb = straight_rgb(mask);
            if (pc.uv.y != 0) rgb = linear_to_srgb(rgb);
            alpha *= dot(rgb, vec3(.2125, .7154, .0721));
        }
        layer *= alpha;
    }
    layer *= pc.params.y * coverage;
    if (layer.a == 0) discard;
    uint mode = uint(pc.params.x);
    if (mode == 0) {
        result = layer;
        return;
    }
    vec4 backdrop = texelFetch(backdrop_image, ivec2(pixel - pc.color.xy), 0);
    if (pc.uv.z != 0) {
        backdrop.rgb = linear_to_srgb(straight_rgb(backdrop)) * backdrop.a;
        layer.rgb = linear_to_srgb(straight_rgb(layer)) * layer.a;
    }
    result = blend_over(backdrop, layer, mode);
    if (pc.uv.z != 0) result.rgb = srgb_to_linear(straight_rgb(result)) * result.a;
}
