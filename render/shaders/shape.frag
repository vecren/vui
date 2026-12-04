#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "clip.glsl"
#include "gradient.glsl"
layout(location=0) in vec2 local;
layout(location=0) out vec4 result;

vec3 wave_curve(float x, float amplitude, float wavelength, float phase) {
    float inverse_half = 2 / wavelength;
    float half_wave = x * inverse_half + 2 * phase;
    float t = fract(half_wave);
    float height = (mod(floor(half_wave), 2) == 0 ? 4 : -4) * amplitude;
    return vec3(height * t * (1 - t), height * (1 - 2 * t) * inverse_half,
                -2 * height * inverse_half * inverse_half);
}

float linear_wave_coverage(vec2 point) {
    vec2 p = point - pc.uv.xy;
    float length_ = pc.radial.x;
    float radius = pc.radial.y;
    float x = clamp(p.x, 0, length_);
    // Project onto the centerline; clamping gives round caps at both endpoints.
    for (int i = 0; i < 3; ++i) {
        vec3 curve = wave_curve(x, pc.radial.z, pc.radial.w, pc.uv.z);
        float dy = curve.x - p.y;
        float derivative = max(0.5, 1 + curve.y * curve.y + dy * curve.z);
        x = clamp(x - (x - p.x + dy * curve.y) / derivative, 0, length_);
    }
    float y = wave_curve(x, pc.radial.z, pc.radial.w, pc.uv.z).x;
    return coverage(length(p - vec2(x, y)) - radius);
}

float shadow_coverage(vec2 p, vec4 rect, float kind, vec4 radii, float sigma) {
    if (sigma == 0)
        return shape_coverage(p, rect, kind, radii);
    vec2 half_size = rect.zw * 0.5;
    vec2 delta = p - rect.xy - half_size;
    float distance;
    if (kind == 2) {
        vec2 radius = max(half_size, vec2(1e-6));
        vec2 unit = delta / radius;
        float length_in_units = length(unit);
        float gradient = length(unit / radius);
        distance = gradient > 0 ? length_in_units * (length_in_units - 1) / gradient
                                : -min(radius.x, radius.y);
        vec2 edge = abs(delta) - half_size;
        distance = max(distance, max(edge.x, edge.y));
    } else {
        distance = box_distance(delta, half_size, kind, radii);
    }
    float x = clamp(distance / sigma, -3, 3);
    // Cut off the remaining Gaussian tail at the edge of the recorded bounds.
    float tail = 1 / (1 + exp(1.5957691 * (x + 0.044715 * x * x * x)));
    float blur = clamp((tail - 0.001213) / 0.997574, 0, 1);
    return mix(coverage(distance), blur, clamp(2 * sigma / max(fwidth(distance), 0.0001), 0, 1));
}

void main() {
    if (pc.params.x == 3) {
        result = pc.color * (linear_wave_coverage(local) * clip_coverage());
        return;
    }
    float alpha;
    if (pc.params.y <= -2) {
        float sigma = -2 - pc.params.y;
        bool outer = pc.image_edges != 0;
        // Outer shadows keep the occluder in uv and place the caster inside the expanded quad.
        vec4 caster = outer ? vec4(pc.rect.xy + 3 * sigma, pc.uv.zw) : pc.uv;
        alpha = shadow_coverage(local, caster, pc.params.x, pc.radial, sigma);
        if (outer)
            alpha *= 1 - shape_coverage(local, pc.uv, pc.params.x, pc.radial);
    } else {
        alpha = shape_coverage(local, pc.rect, pc.params.x, pc.radial);
        if (pc.params.y >= 0) {
            float width = pc.params.y;
            vec4 inner = pc.rect + vec4(width, width, -2 * width, -2 * width);
            alpha = max(0, alpha - shape_coverage(local, inner, pc.params.x, pc.uv));
        }
    }
    vec4 color = pc.params.y == -1 ? gradient_color() : pc.color;
    result = color * (alpha * clip_coverage());
}
