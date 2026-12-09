#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "clip.glsl"
#include "srgb.glsl"
layout(set=0,binding=0) uniform sampler2D source;
layout(location=0) in vec2 local;
layout(location=0) out vec4 result;

const float normal_density = 0.3989422804;

float gaussian_cdf(float x) {
    float a = abs(x);
    float t = 1 / (1 + 0.2316419 * a);
    float tail = normal_density * exp(-0.5 * a * a) * t *
        (0.31938153 + t * (-0.356563782 + t * (1.781477937 + t * (-1.821255978 + t * 1.330274429))));
    return x < 0 ? tail : 1 - tail;
}

vec4 outset_radii(vec4 radii, float spread) {
    return mix(radii, radii + spread, greaterThan(radii, vec4(0)));
}

// Integrate the portion of the box removed by this corner, in units of sigma.
float corner_cutout(vec2 p, float radius) {
    if (radius <= 0 || p.x < -3 || p.x > radius + 3)
        return 0;
    float start = max(0, p.y - 3);
    float finish = min(radius, p.y + 3);
    float step = (finish - start) / 8;
    if (step <= 0)
        return 0;

    float left = gaussian_cdf(-p.x);
    float sum = 0;
    for (int i = 0; i < 8; ++i) {
        float y = start + (float(i) + 0.5) * step;
        float from_center = radius - y;
        float width = radius - sqrt(max(0, radius * radius - from_center * from_center));
        float dy = y - p.y;
        sum += exp(-0.5 * dy * dy) * (gaussian_cdf(width - p.x) - left);
    }
    return normal_density * step * sum;
}

float rounded_shadow(vec2 p, vec2 size, vec4 radii) {
    float x = gaussian_cdf(size.x - p.x) - gaussian_cdf(-p.x);
    float y = gaussian_cdf(size.y - p.y) - gaussian_cdf(-p.y);
    float box = x * y;
    float corners = corner_cutout(p, radii.x)
                  + corner_cutout(vec2(size.x - p.x, p.y), radii.y)
                  + corner_cutout(size - p, radii.z)
                  + corner_cutout(vec2(p.x, size.y - p.y), radii.w);
    return clamp(box - corners, 0, 1);
}

void main() {
    float mask = clip_coverage();
    if (any(lessThan(local, vec2(0))) || any(greaterThanEqual(local, pc.surface.xy)))
        mask = 0;

    float sigma = pc.uv.y;
    vec4 color = texture(source, local / pc.surface.xy);
    float alpha = color.a * mask;
    if (alpha == 1) {
        result = color;
        return;
    }

    float shadow = 0;
    if (sigma > 0 && mask < 1) {
        float spread = pc.uv.z;
        vec2 p = (local + spread - vec2(0, pc.uv.x)) / sigma;
        vec2 size = (pc.surface.xy + 2 * spread) / sigma;
        vec4 radii = outset_radii(pc.radial, spread) / sigma;
        float blur = rounded_shadow(p, size, radii) * pc.params.x;
        shadow = blur * (1 - mask);
    }

    // Encode premultiplied sRGB for the compositor's surface buffer.
    vec3 rgb = alpha > 0 ? linear_to_srgb(clamp(color.rgb / color.a, 0, 1)) * alpha : vec3(0);
    result = vec4(srgb_to_linear(rgb), alpha + shadow * (1 - alpha));
}
