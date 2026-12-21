vec3 srgb_to_linear(vec3 rgb) {
    return mix(rgb / 12.92, pow(max((rgb + 0.055) / 1.055, 0), vec3(2.4)),
               greaterThan(rgb, vec3(0.04045)));
}

vec3 linear_to_srgb(vec3 rgb) {
    return mix(rgb * 12.92, 1.055 * pow(max(rgb, 0), vec3(1.0 / 2.4)) - 0.055,
               greaterThan(rgb, vec3(0.0031308)));
}

vec4 encode_premultiplied(vec4 color) {
    return color.a > 0.0 ? vec4(linear_to_srgb(clamp(color.rgb / color.a, 0.0, 1.0)) * color.a, color.a) : vec4(0);
}

vec4 decode_premultiplied(vec4 color) {
    return color.a > 0.0 ? vec4(srgb_to_linear(clamp(color.rgb / color.a, 0.0, 1.0)) * color.a, color.a) : vec4(0);
}
