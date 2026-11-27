vec3 srgb_to_linear(vec3 rgb) {
    return mix(rgb / 12.92, pow(max((rgb + 0.055) / 1.055, 0), vec3(2.4)),
               greaterThan(rgb, vec3(0.04045)));
}

vec3 linear_to_srgb(vec3 rgb) {
    return mix(rgb * 12.92, 1.055 * pow(max(rgb, 0), vec3(1.0 / 2.4)) - 0.055,
               greaterThan(rgb, vec3(0.0031308)));
}
