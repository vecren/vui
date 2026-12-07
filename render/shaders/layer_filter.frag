#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "srgb.glsl"
#include "blend.glsl"

layout(set=0,binding=0) uniform sampler2D input_image;
layout(set=0,binding=3) uniform sampler2D second_image;
layout(std430,set=0,binding=5) readonly buffer EffectConstants { vec4 constants[]; };
layout(location=0) out vec4 result;

vec4 read_texel(sampler2D image, ivec2 pixel) {
    if (any(lessThan(pixel, ivec2(0))) || any(greaterThanEqual(pixel, textureSize(image, 0))))
        return vec4(0);
    vec4 color = texelFetch(image, pixel, 0);
    if (pc.radial.w != 0) color.rgb = linear_to_srgb(straight_rgb(color)) * color.a;
    return color;
}

vec4 sample_image(sampler2D image, vec2 point) {
    vec2 size = vec2(textureSize(image, 0));
    if (any(lessThanEqual(point, vec2(-.5))) || any(greaterThanEqual(point, size + .5)))
        return vec4(0);
    if (pc.radial.w == 0 && all(greaterThanEqual(point, vec2(.5))) && all(lessThanEqual(point, size - .5)))
        return texture(image, point / size);
    vec2 position = point - .5;
    ivec2 base = ivec2(floor(position));
    vec2 weights = fract(position);
    vec4 low = mix(read_texel(image, base), read_texel(image, base + ivec2(1, 0)), weights.x);
    vec4 high = mix(read_texel(image, base + ivec2(0, 1)), read_texel(image, base + ivec2(1, 1)), weights.x);
    return mix(low, high, weights.y);
}

vec4 filter_composite(vec4 first, vec4 second, uint operation) {
    switch (operation) {
    case 1: return first * second.a;
    case 2: return first * (1 - second.a);
    case 3: return first * second.a + second * (1 - first.a);
    case 4: return first * (1 - second.a) + second * (1 - first.a);
    case 5:
        vec4 color = clamp(pc.color.x * first * second + pc.color.y * first + pc.color.z * second + pc.color.w, 0, 1);
        return vec4(min(color.rgb, vec3(color.a)), color.a);
    default: return first + second * (1 - first.a);
    }
}

void main() {
    vec2 point = surface_pixel();
    vec2 first_point = point - pc.uv.zw;
    uint kind = uint(pc.params.x);
    if (kind == 3) {
        result = pc.color;
        return;
    }
    if (kind == 0) {
        float ratio = exp(-.5 / (pc.color.z * pc.color.z));
        float decay = ratio * ratio;
        float weight = 1;
        float sum = 1;
        result = sample_image(input_image, first_point);
        for (int tap = 1; tap <= int(pc.color.w); ++tap) {
            weight *= ratio;
            ratio *= decay;
            vec2 delta = float(tap) * pc.color.xy;
            result += weight * (sample_image(input_image, first_point + delta) + sample_image(input_image, first_point - delta));
            sum += 2 * weight;
        }
        result /= sum;
    } else if (kind == 1) {
        result = sample_image(input_image, first_point - pc.uv.xy);
    } else {
        vec4 first = read_texel(input_image, ivec2(floor(first_point)));
        if (kind == 2) {
            uint base = uint(pc.uv.x);
            vec4 straight = vec4(straight_rgb(first), first.a);
            result = clamp(vec4(dot(straight, constants[base]), dot(straight, constants[base + 1]),
                                dot(straight, constants[base + 2]), dot(straight, constants[base + 3])) + constants[base + 4], 0, 1);
            result.rgb *= result.a;
        } else if (kind == 7) {
            result = vec4(0, 0, 0, first.a);
        } else {
            vec4 second = read_texel(second_image, ivec2(floor(point - pc.radial.xy)));
            result = kind == 5 ? blend_over(second, first, uint(pc.params.y))
                               : filter_composite(first, second, uint(pc.params.y));
        }
    }
    if (pc.radial.w != 0) result.rgb = srgb_to_linear(straight_rgb(result)) * result.a;
}
