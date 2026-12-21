layout(local_size_x = 8, local_size_y = 8) in;
layout(std430, set = 0, binding = 1) readonly buffer Scene { uint data[]; };

float scalar(uint at) {
    return uintBitsToFloat(data[at]);
}

vec4 values(uint at) {
    return vec4(scalar(at), scalar(at+1), scalar(at+2), scalar(at+3));
}

vec2 transform(uint at, vec2 p) {
    precise vec2 local = vec2(scalar(at) * p.x + scalar(at+1) * p.y + scalar(at+2),
                              scalar(at+3) * p.x + scalar(at+4) * p.y + scalar(at+5));
    return local;
}

vec3 decode_srgb(vec3 v) {
    return mix(v / 12.92, pow(max((v + 0.055) / 1.055, 0), vec3(2.4)), greaterThan(v, vec3(0.04045)));
}

vec3 encode_srgb(vec3 v) {
    return mix(v * 12.92, 1.055 * pow(max(v, 0), vec3(1.0 / 2.4)) - 0.055, greaterThan(v, vec3(0.0031308)));
}

float path_coverage(uint shape, vec2 pixel) {
    uint y = uint(pixel.y);
    if (y < data[shape+2] || y >= data[shape+3]) return 0;
    uint row = data[shape+4] + (y - data[shape+2]) * 2;
    uint start = data[row], count = data[row+1];
    vec4 xs = pixel.x + vec4(.125, .375, .625, .875);
    int inside = 0;
    for (int j = 0; j < 4; ++j) {
        float sy = pixel.y + .125 + .25 * j;
        ivec4 winding = ivec4(0);
        for (uint i = 0; i < count; ++i) {
            vec4 edge = values(data[start+i]);
            if ((edge.y <= sy) == (edge.w <= sy)) continue;
            // Different reciprocal rounding can flip a subpixel exactly on an edge.
            precise float edge_x = (sy - edge.y) * (edge.z - edge.x);
            precise vec4 ray_x = (xs - edge.x) * (edge.w - edge.y);
            if (edge.y < edge.w) winding += ivec4(lessThan(ray_x, vec4(edge_x)));
            else winding -= ivec4(greaterThan(ray_x, vec4(edge_x)));
        }
        if (data[shape+1] != 0) winding &= 1;
        ivec4 hits = ivec4(notEqual(winding, ivec4(0)));
        inside += hits.x + hits.y + hits.z + hits.w;
    }
    return float(inside) / 16;
}

float corner(vec2 delta, vec4 radii) {
    return delta.y < 0 ? (delta.x < 0 ? radii.x : radii.y) : (delta.x < 0 ? radii.w : radii.z);
}

bool contains(uint kind, vec2 p, vec4 rect, vec4 radii) {
    if (any(lessThan(p, rect.xy)) || any(greaterThanEqual(p, rect.xy + rect.zw))) return false;
    if (kind == 1) return true;
    precise vec2 extent = rect.zw * .5;
    precise vec2 delta = p - rect.xy - extent;
    if (kind == 3) {
        vec2 unit = delta / extent;
        return dot(unit, unit) <= 1;
    }
    float r = corner(delta, radii);
    precise vec2 diff = max(abs(delta) - (extent - r), 0);
    precise float squared = diff.x * diff.x + diff.y * diff.y;
    return squared <= r * r;
}

float coverage(uint shape, vec2 pixel) {
    if (shape == 0) return 1;
    uint kind = data[shape];
    if (kind == 4) return path_coverage(shape, pixel);
    vec4 rect = values(shape+7), radii = values(shape+11);
    float width = scalar(shape+15);
    vec4 inner = rect + vec4(width, width, -2 * width, -2 * width);
    vec4 inner_radii = max(radii - width, 0);
    float total = 0;
    for (int j = 0; j < 4; ++j) {
        for (int i = 0; i < 4; ++i) {
            vec2 p = transform(shape+1, pixel + vec2(.125) + vec2(i,j) * .25);
            if (contains(kind, p, rect, radii) && !(width > 0 && contains(kind, p, inner, inner_radii)))
                total += 1;
        }
    }
    return total / 16;
}

float clip_coverage(uint clip, vec2 pixel) {
    float alpha = 1;
    while (clip != 0 && alpha > 0) {
        alpha *= coverage(data[clip+1], pixel);
        clip = data[clip];
    }
    return alpha;
}

float shadow(uint shape, vec2 pixel, float sigma) {
    if (sigma == 0) return coverage(shape, pixel);
    vec4 rect = values(shape+7);
    vec2 extent = rect.zw * .5;
    vec2 delta = transform(shape+1, pixel + .5) - rect.xy - extent;
    float dist;
    if (data[shape] == 3) {
        vec2 radius = max(extent, vec2(1e-6));
        vec2 unit = delta / radius;
        float len = length(unit), grad = length(unit / radius);
        dist = grad > 0 ? len * (len - 1) / grad : -min(radius.x, radius.y);
        vec2 edge = abs(delta) - extent;
        dist = max(dist, max(edge.x, edge.y));
    } else {
        float r = data[shape] == 2 ? corner(delta, values(shape+11)) : 0;
        vec2 q = abs(delta) - (extent - r);
        dist = length(max(q, 0)) + min(max(q.x, q.y), 0) - r;
    }
    float x = clamp(dist / sigma, -3, 3);
    float tail = 1 / (1 + exp(1.5957691 * (x + .044715 * x * x * x)));
    return clamp((tail - .001213) / .997574, 0, 1);
}

bool radial(vec2 p, vec4 circles, out float t) {
    vec2 d = circles.xy;
    float r0 = circles.z, dr = circles.w;
    if ((d == vec2(0) && dr == 0) || (r0 == 0 && dr == 0)) return false;
    float a = dot(d,d) - dr * dr;
    float b = -dot(p,d) - r0 * dr;
    float c = dot(p,p) - r0 * r0;
    if (a == 0) {
        if (b == 0) return false;
        t = -c / (2 * b);
        return fma(t, dr, r0) >= 0;
    }
    float disc = fma(-a, c, b * b);
    if (disc < 0) return false;
    float root = sqrt(disc);
    float q = -b - (b >= 0 ? root : -root);
    float left = q / a;
    float right = q != 0 ? c / q : left;
    t = max(left, right);
    if (fma(t, dr, r0) >= 0) return true;
    t = min(left, right);
    return fma(t, dr, r0) >= 0;
}

vec4 gradient(uint base, vec2 center) {
    vec2 p = transform(base+1, center);
    vec4 geometry = values(base+7);
    float t;
    bool solid = false;
    if (data[base] == 1) {
        float squared = dot(geometry.xy, geometry.xy);
        solid = squared == 0;
        t = solid ? 1 : dot(p, geometry.xy) / squared;
    } else if (!radial(p, geometry, t)) return vec4(0);
    if (isnan(t)) return vec4(0);
    uint spread = data[base+11];
    if (spread != 0 && !solid) {
        if (isinf(t)) return vec4(0);
        t = spread == 1 ? fract(t) : 1 - abs(mod(t, 2) - 1);
    }
    t = clamp(t, 0, 1);
    uint count = data[base+13], stops = base + 14;
    uint lo = 0, hi = count;
    while (lo < hi) {
        uint mid = (lo + hi) / 2;
        if (scalar(stops + mid * 5) <= t) lo = mid + 1;
        else hi = mid;
    }
    uint stop = stops + lo * 5;
    vec4 color;
    if (lo == 0) color = values(stop+1);
    else if (lo == count) color = values(stop-4);
    else {
        float a = scalar(stop-5), b = scalar(stop);
        color = mix(values(stop-4), values(stop+1), (t-a)/(b-a));
    }
    if (data[base+12] != 0) color.rgb = decode_srgb(color.rgb);
    return vec4(color.rgb * color.a, color.a);
}

vec4 texel(uint cmd, ivec2 p, ivec2 lo, ivec2 hi) {
    uvec2 pos = uvec2(clamp(p, lo, hi));
    vec4 rgba = unpackUnorm4x8(data[data[cmd+16] + pos.y * data[cmd+14] + pos.x]);
    uint mode = data[cmd+18];
    if (mode == 1) return vec4(rgba.a);
    if (mode == 2) return rgba;
    return vec4(decode_srgb(rgba.rgb) * rgba.a, rgba.a);
}

vec4 bitmap(uint cmd, vec2 center) {
    vec2 uv = transform(cmd+8, center);
    vec4 src = values(cmd+19);
    ivec2 lo = max(ivec2(floor(src.xy)), ivec2(0));
    ivec2 hi = min(ivec2(ceil(src.xy + src.zw)), ivec2(data[cmd+14],data[cmd+15])) - 1;
    uv = clamp(uv, vec2(lo), vec2(hi)+1);
    if (data[cmd+17] == 0) return texel(cmd, ivec2(floor(uv)), lo, hi);
    ivec2 pos = ivec2(floor(uv - .5));
    vec2 f = fract(uv - .5);
    vec4 a = mix(texel(cmd, pos, lo, hi), texel(cmd, pos + ivec2(1,0), lo, hi), f.x);
    vec4 b = mix(texel(cmd, pos + ivec2(0,1), lo, hi), texel(cmd, pos + ivec2(1), lo, hi), f.x);
    return mix(a, b, f.y);
}

vec4 shade(uvec2 xy) {
    vec2 pixel = vec2(xy);
    uvec2 tile = xy / 16;
    uint entry = data[3] + 2 * (tile.y * data[2] + tile.x);
    uint start = data[entry], count = data[entry+1];
    vec4 color = vec4(0), back[8], content[8];
    uint depth = 0;
    for (uint i = 0; i < count; ++i) {
        uint cmd = data[start+i], op = data[cmd];
        if (op == 4) {
            back[depth++] = color;
            color = vec4(0);
            continue;
        }
        if (op == 5) {
            content[depth-1] = color;
            color = vec4(0);
            continue;
        }
        float alpha = clip_coverage(data[cmd+1], pixel);
        vec4 source;
        if (op == 6) {
            --depth;
            uint mask = data[cmd+8];
            if (mask != 0) {
                float factor = color.a;
                if (mask == 2 && factor > 0) {
                    vec3 rgb = color.rgb / color.a;
                    if (data[cmd+10] != 0) rgb = encode_srgb(rgb);
                    factor *= dot(rgb, vec3(.2125, .7154, .0721));
                }
                color = content[depth] * factor;
            }
            source = color * scalar(cmd+7);
            color = back[depth];
            if (data[cmd+11] != 0) {
                source *= alpha;
                if (source.a == 0.0) continue;
                source.rgb = encode_srgb(source.rgb / source.a) * source.a;
                if (color.a > 0.0) color.rgb = encode_srgb(color.rgb / color.a) * color.a;
                color = source + color * (1.0 - source.a);
                color.rgb = decode_srgb(color.rgb / color.a) * color.a;
                continue;
            }
        } else {
            if (alpha == 0) continue;
            uint shape = data[cmd+2];
            if (op == 2) {
                alpha *= shadow(shape, pixel, scalar(cmd+8));
                if (data[cmd+9] != 0) alpha *= 1 - coverage(data[cmd+9], pixel);
            } else {
                alpha *= coverage(shape, pixel);
            }
            if (alpha == 0) continue;
            source = values(cmd+4);
            if (op == 3) source *= bitmap(cmd, pixel + .5);
            if (data[cmd+3] != 0) source *= gradient(data[cmd+3], pixel + .5);
        }
        source *= alpha;
        color = source + color * (1 - source.a);
    }
    return color;
}
