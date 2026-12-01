vec3 straight_rgb(vec4 color) {
    return color.a > 0 ? clamp(color.rgb / color.a, 0, 1) : vec3(0);
}

float blend_lum(vec3 rgb) {
    return dot(rgb, vec3(0.3, 0.59, 0.11));
}

float blend_sat(vec3 rgb) {
    return max(max(rgb.r, rgb.g), rgb.b) - min(min(rgb.r, rgb.g), rgb.b);
}

vec3 set_blend_lum(vec3 rgb, float lum) {
    rgb += lum - blend_lum(rgb);
    float low = min(min(rgb.r, rgb.g), rgb.b);
    float high = max(max(rgb.r, rgb.g), rgb.b);
    if (low < 0) rgb = lum + (rgb - lum) * lum / (lum - low);
    if (high > 1) rgb = lum + (rgb - lum) * (1 - lum) / (high - lum);
    return rgb;
}

vec3 set_blend_sat(vec3 rgb, float sat) {
    float low = min(min(rgb.r, rgb.g), rgb.b);
    float range = blend_sat(rgb);
    return range > 0 ? (rgb - low) * (sat / range) : vec3(0);
}

float blend_channel(float d, float s, uint mode) {
    switch (mode) {
    case 1: return d * s;
    case 2: return d + s - d * s;
    case 3: return d <= .5 ? 2 * d * s : 1 - 2 * (1 - d) * (1 - s);
    case 4: return min(d, s);
    case 5: return max(d, s);
    case 6: return d == 0 ? 0 : (s == 1 ? 1 : min(1, d / (1 - s)));
    case 7: return d == 1 ? 1 : (s == 0 ? 0 : 1 - min(1, (1 - d) / s));
    case 8: return s <= .5 ? 2 * d * s : 1 - 2 * (1 - d) * (1 - s);
    case 9:
        if (s <= .5) return d - (1 - 2 * s) * d * (1 - d);
        return d + (2 * s - 1) * ((d <= .25 ? ((16 * d - 12) * d + 4) * d : sqrt(d)) - d);
    case 10: return abs(d - s);
    case 11: return d + s - 2 * d * s;
    default: return s;
    }
}

vec3 blend_rgb(vec3 d, vec3 s, uint mode) {
    switch (mode) {
    case 12: return set_blend_lum(set_blend_sat(s, blend_sat(d)), blend_lum(d));
    case 13: return set_blend_lum(set_blend_sat(d, blend_sat(s)), blend_lum(d));
    case 14: return set_blend_lum(s, blend_lum(d));
    case 15: return set_blend_lum(d, blend_lum(s));
    default: return vec3(blend_channel(d.r, s.r, mode), blend_channel(d.g, s.g, mode), blend_channel(d.b, s.b, mode));
    }
}

vec4 blend_over(vec4 d, vec4 s, uint mode) {
    if (mode == 0) return s + d * (1 - s.a);
    if (mode == 16) return min(d + s, vec4(1));
    float overlap = d.a * s.a;
    vec3 rgb = s.rgb * (1 - d.a) + d.rgb * (1 - s.a) + blend_rgb(straight_rgb(d), straight_rgb(s), mode) * overlap;
    return vec4(rgb, d.a + s.a - overlap);
}
