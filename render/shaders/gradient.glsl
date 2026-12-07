#include "srgb.glsl"

layout(std430, set=0, binding=5) readonly buffer Gradients { vec4 gradient_data[]; };

bool radial_parameter(vec2 p, vec4 circles, bool tangent_periodic, out float t, out bool averaged) {
    vec2 direction = circles.xy;
    float r0 = circles.z;
    float dr = circles.w - r0;
    averaged = false;
    if ((direction == vec2(0) && dr == 0) || (r0 == 0 && circles.w == 0))
        return false;

    float a = dot(direction, direction) - dr * dr;
    float b = -dot(p, direction) - r0 * dr;
    float c = dot(p, p) - r0 * r0;
    if (a == 0 || tangent_periodic) {
        if (tangent_periodic && b >= 0) {
            averaged = true;
            t = 0;
            return true;
        }
        if (b == 0) return false;
        t = -c / (2 * b);
        return fma(t, dr, r0) >= 0;
    }
    float discriminant = fma(-a, c, b * b);
    if (discriminant < 0) return false;
    float root = sqrt(discriminant);
    float q = -b - (b >= 0 ? root : -root);
    float left = q / a;
    float right = q != 0 ? c / q : left;
    t = max(left, right);
    if (fma(t, dr, r0) >= 0) return true;
    t = min(left, right);
    return fma(t, dr, r0) >= 0;
}

vec4 gradient_stop(uint base, uint index) {
    return gradient_data[base + index * 2];
}

float gradient_offset(uint base, uint index) {
    return gradient_data[base + index * 2 + 1].x;
}

vec4 interpolate_stops(uint base, uint stop_count, float t) {
    // Upper bound keeps the later color when two offsets share a position.
    uint lower = 0;
    uint upper = stop_count;
    while (lower < upper) {
        uint mid = (lower + upper) / 2;
        if (gradient_offset(base, mid) <= t) lower = mid + 1;
        else upper = mid;
    }
    if (lower == 0) return gradient_stop(base, 0);
    if (lower == stop_count) return gradient_stop(base, stop_count - 1);
    float start = gradient_offset(base, lower - 1);
    float end = gradient_offset(base, lower);
    return mix(gradient_stop(base, lower - 1), gradient_stop(base, lower), (t - start) / (end - start));
}

vec4 gradient_color() {
    if (pc.uv.w == 0) return pc.color;
    uint base = uint(pc.uv.w) - 1;
    vec4 x = gradient_data[base];
    vec4 y = gradient_data[base + 1];
    vec4 geometry = gradient_data[base + 2];
    vec4 options = gradient_data[base + 3];
    base += 4;
    uint stop_count = uint(options.x);
    vec3 screen = vec3(surface_pixel() / vec2(pc.row0.w, pc.row1.w), 1);
    vec2 p = vec2(dot(x.xyz, screen), dot(y.xyz, screen));

    float t;
    bool constant_color = false;
    bool averaged = false;
    if (x.w == 0) {
        float length_squared = dot(geometry.xy, geometry.xy);
        constant_color = length_squared == 0;
        t = constant_color ? 1 : dot(p, geometry.xy) / length_squared;
    } else if (!radial_parameter(p, geometry, options.z != 0, t, averaged)) {
        return vec4(0);
    }
    if (isnan(t)) return vec4(0);
    if (!constant_color && !averaged && y.w != 0) {
        if (isinf(t)) return vec4(0);
        t = y.w == 1 ? fract(t) : 1 - abs(mod(t, 2) - 1);
    }
    vec4 color = averaged ? gradient_data[base + stop_count * 2] : interpolate_stops(base, stop_count, clamp(t, 0, 1));
    if (options.y != 0) color.rgb = srgb_to_linear(color.rgb);
    return vec4(color.rgb * color.a, color.a) * pc.color;
}
