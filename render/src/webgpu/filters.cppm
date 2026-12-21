module vui.render:webgpu.filters;
import rstd;
import vui;

using namespace rstd::literals;

namespace vui::gpu {
static_assert(unsigned(LayerBlend::Normal) == 0 && unsigned(LayerBlend::PlusLighter) == 16);
static_assert(unsigned(MaskMode::Alpha) == 1 && unsigned(MaskMode::Luminance) == 2);
static_assert(unsigned(LayerColorSpace::LinearRgb) == 0 && unsigned(LayerColorSpace::Srgb) == 1);
static_assert(unsigned(FilterKind::Blur) == 0 && unsigned(FilterKind::Merge) == 6);
static_assert(unsigned(FilterComposite::Over) == 0 && unsigned(FilterComposite::Arithmetic) == 5);

constexpr auto filter_colors = R"wgsl(
fn fx_straight(c: vec4f) -> vec3f {
    if (c.a <= 0.0) { return vec3f(0.0); }
    return clamp(c.rgb / c.a, vec3f(0.0), vec3f(1.0));
}

fn fx_input(c: vec4f, srgb: bool) -> vec4f {
    if (srgb) { return vec4f(encode_rgb(fx_straight(c)) * c.a, c.a); }
    return c;
}

fn fx_output(c: vec4f, srgb: bool) -> vec4f {
    if (srgb) { return vec4f(decode_rgb(fx_straight(c)) * c.a, c.a); }
    return c;
}

)wgsl"_str;

constexpr auto filter_shader = R"wgsl(
fn fx_lum(c: vec3f) -> f32 {
    return dot(c, vec3f(0.3, 0.59, 0.11));
}

fn fx_sat(c: vec3f) -> f32 {
    return max(max(c.r, c.g), c.b) - min(min(c.r, c.g), c.b);
}

fn fx_with_lum(c: vec3f, lum: f32) -> vec3f {
    var rgb = c + (lum - fx_lum(c));
    let low = min(min(rgb.r, rgb.g), rgb.b);
    let high = max(max(rgb.r, rgb.g), rgb.b);
    if (low < 0.0) { rgb = lum + (rgb - lum) * (lum / (lum - low)); }
    if (high > 1.0) { rgb = lum + (rgb - lum) * ((1.0 - lum) / (high - lum)); }
    return rgb;
}

fn fx_with_sat(c: vec3f, sat: f32) -> vec3f {
    let span = fx_sat(c);
    if (span <= 0.0) { return vec3f(0.0); }
    return (c - min(min(c.r, c.g), c.b)) * (sat / span);
}

fn fx_channel(d: f32, s: f32, mode: u32) -> f32 {
    switch mode {
        case 1u: { return d * s; }
        case 2u: { return d + s - d * s; }
        case 3u: { return select(1.0 - 2.0 * (1.0 - d) * (1.0 - s), 2.0 * d * s, d <= 0.5); }
        case 4u: { return min(d, s); }
        case 5u: { return max(d, s); }
        case 6u: {
            if (d == 0.0) { return 0.0; }
            if (s == 1.0) { return 1.0; }
            return min(1.0, d / (1.0 - s));
        }
        case 7u: {
            if (d == 1.0) { return 1.0; }
            if (s == 0.0) { return 0.0; }
            return 1.0 - min(1.0, (1.0 - d) / s);
        }
        case 8u: { return select(1.0 - 2.0 * (1.0 - d) * (1.0 - s), 2.0 * d * s, s <= 0.5); }
        case 9u: {
            if (s <= 0.5) { return d - (1.0 - 2.0 * s) * d * (1.0 - d); }
            let g = select(sqrt(d), ((16.0 * d - 12.0) * d + 4.0) * d, d <= 0.25);
            return d + (2.0 * s - 1.0) * (g - d);
        }
        case 10u: { return abs(d - s); }
        case 11u: { return d + s - 2.0 * d * s; }
        default: { return s; }
    }
}

fn fx_rgb(d: vec3f, s: vec3f, mode: u32) -> vec3f {
    switch mode {
        case 12u: { return fx_with_lum(fx_with_sat(s, fx_sat(d)), fx_lum(d)); }
        case 13u: { return fx_with_lum(fx_with_sat(d, fx_sat(s)), fx_lum(d)); }
        case 14u: { return fx_with_lum(s, fx_lum(d)); }
        case 15u: { return fx_with_lum(d, fx_lum(s)); }
        default: {
            return vec3f(fx_channel(d.r, s.r, mode), fx_channel(d.g, s.g, mode), fx_channel(d.b, s.b, mode));
        }
    }
}

fn fx_over(d: vec4f, s: vec4f, mode: u32) -> vec4f {
    if (mode == 0u) { return s + d * (1.0 - s.a); }
    if (mode == 16u) { return min(d + s, vec4f(1.0)); }
    let overlap = d.a * s.a;
    let rgb = s.rgb * (1.0 - d.a) + d.rgb * (1.0 - s.a)
              + fx_rgb(fx_straight(d), fx_straight(s), mode) * overlap;
    return vec4f(rgb, d.a + s.a - overlap);
}

fn fx_combine(s: vec4f, d: vec4f, operation: u32, k: vec4f) -> vec4f {
    switch operation {
        case 1u: { return s * d.a; }
        case 2u: { return s * (1.0 - d.a); }
        case 3u: { return s * d.a + d * (1.0 - s.a); }
        case 4u: { return s * (1.0 - d.a) + d * (1.0 - s.a); }
        case 5u: {
            let c = clamp(k.x * s * d + k.y * s + k.z * d + k.w, vec4f(0.0), vec4f(1.0));
            return vec4f(min(c.rgb, vec3f(c.a)), c.a);
        }
        default: { return s + d * (1.0 - s.a); }
    }
}

fn fx_texel(img: texture_2d<f32>, smp: sampler, p: vec2f, srgb: bool) -> vec4f {
    let size = vec2f(textureDimensions(img));
    if (any(p < vec2f(0.0)) || any(p >= size)) { return vec4f(0.0); }
    return fx_input(textureSampleLevel(img, smp, (floor(p) + 0.5) / size, 0.0), srgb);
}

fn fx_sample(p: vec2f, srgb: bool, backdrop: bool) -> vec4f {
    let size = vec2f(textureDimensions(tex0));
    let center = clamp(p, vec2f(0.5), size - 0.5);
    if (backdrop) { return fx_input(textureSampleLevel(tex0, samp0, center / size, 0.0), srgb); }
    let edge = clamp(min(p + 0.5, size + 0.5 - p), vec2f(0.0), vec2f(1.0));
    if (any(edge == vec2f(0.0))) { return vec4f(0.0); }
    if (!srgb) { return textureSampleLevel(tex0, samp0, center / size, 0.0) * (edge.x * edge.y); }
    // In sRGB mode convert the four texels before interpolation.
    let weights = fract(p - 0.5);
    let base = floor(p - 0.5);
    let a = fx_texel(tex0, samp0, base, true);
    if (all(weights == vec2f(0.0))) { return a; }
    let b = fx_texel(tex0, samp0, base + vec2f(1,0), true);
    let c = fx_texel(tex0, samp0, base + vec2f(0,1), true);
    let d = fx_texel(tex0, samp0, base + vec2f(1,1), true);
    return mix(mix(a, b, weights.x), mix(c, d, weights.x), weights.y);
}

fn fx_mirror(p: vec2f, bounds: vec4f) -> vec2f {
    if (bounds.z <= 0.0) { return p; }
    let period = (p - bounds.xy) / (2.0 * bounds.zw);
    let folded = (1.0 - abs(2.0 * fract(period) - 1.0)) * bounds.zw;
    return bounds.xy + clamp(folded, vec2f(0.5), bounds.zw - 0.5);
}
fn fx_gaussian(p: vec2f, kernel: vec4f, srgb: bool, backdrop: bool, bounds: vec4f) -> vec4f {
    var result = fx_sample(fx_mirror(p, bounds), srgb, backdrop);
    if (kernel.z <= 0.0 || kernel.w < 1.0) { return result; }
    let span = dot(abs(kernel.xy), bounds.zw);
    if (span > 0.0 && kernel.z >= 2.0 * span) {
        let count = clamp(round(span), 1.0, 512.0);
        var mean = vec4f(0.0);
        for (var i = 0u; i < u32(count); ++i) {
            let point = bounds.xy + bounds.zw * ((f32(i) + 0.5) / count);
            mean += fx_sample(select(p, point, kernel.xy != vec2f(0.0)), srgb, backdrop);
        }
        return mean / count;
    }
    var ratio = exp(-0.5 / (kernel.z * kernel.z));
    let decay = ratio * ratio;
    let radius = u32(kernel.w);
    let pair = !srgb && ((abs(kernel.x) == 1.0 && kernel.y == 0.0) ||
                         (abs(kernel.y) == 1.0 && kernel.x == 0.0)) && all(fract(p) == vec2f(0.5));
    var weight = 1.0;
    var total = 1.0;
    for (var tap = 1u; tap <= radius; tap++) {
        weight *= ratio;
        ratio *= decay;
        if (weight == 0.0) { break; }
        var distance = f32(tap);
        var scale = weight;
        if (pair && tap < radius) {
            weight *= ratio;
            ratio *= decay;
            scale += weight;
            distance += weight / scale;
            tap++;
        }
        let delta = distance * kernel.xy;
        result += scale * (fx_sample(fx_mirror(p - delta, bounds), srgb, backdrop) + fx_sample(fx_mirror(p + delta, bounds), srgb, backdrop));
        total += 2.0 * scale;
    }
    return result / total;
}

fn filter_color(v: Varyings, item: Item) -> vec4f {
    let kind = u32(item.a.x);
    let mode = u32(item.a.y);
    let srgb = item.a.z != 0.0;
    let p = v.position.xy - item.b.zw;
    if (kind == 3u) { return item.color; }
    if (kind == 0u || kind == 8u) {
        return fx_output(fx_gaussian(p, item.color, srgb, kind == 8u, item.d), srgb);
    }
    if (kind == 1u) { return fx_output(fx_sample(p - item.b.xy, srgb, false), srgb); }
    let a = fx_texel(tex0, samp0, p, srgb);
    if (kind == 7u) { return vec4f(0.0, 0.0, 0.0, a.a); }
    if (kind == 2u) {
        let s = vec4f(fx_straight(a), a.a);
        let c = clamp(vec4f(dot(s, item.c), dot(s, item.d), dot(s, item.e), dot(s, item.f))
                      + item.radii, vec4f(0.0), vec4f(1.0));
        return fx_output(vec4f(c.rgb * c.a, c.a), srgb);
    }
    let b = fx_texel(tex1, samp1, v.position.xy - item.c.xy, srgb);
    if (kind == 5u) { return fx_output(fx_over(b, a, mode), srgb); }
    return fx_output(fx_combine(a, b, select(mode, 0u, kind == 6u), item.color), srgb);
}

fn composite_color(v: Varyings, item: Item) -> vec4f {
    var s = textureSampleLevel(tex0, samp0, v.uv, 0.0);
    let mask_mode = u32(item.a.y);
    if (mask_mode != 0u) {
        let mask = textureSampleLevel(tex1, samp1, v.uv, 0.0);
        var alpha = mask.a;
        if (mask_mode == 2u) {
            let m = fx_input(mask, item.a.w != 0.0);
            alpha = dot(m.rgb, vec3f(0.2125, 0.7154, 0.0721));
        }
        s *= alpha;
    }
    s *= item.color.a;
    let mode = u32(item.a.x);
    if ((mode == 0u && item.a.z == 0.0) || s.a <= 0.0) { return s; }
    let uv = v.position.xy / vec2f(textureDimensions(tex2));
    let d = textureSampleLevel(tex2, samp2, uv, 0.0);
    let srgb = item.a.z != 0.0;
    let combined = fx_output(fx_over(fx_input(d, srgb), fx_input(s, srgb), mode), srgb);
    // Fixed-function source-over adds the backdrop contribution once more.
    var alpha = s.a;
    if (d.a >= 1.0) {
        return vec4f(combined.rgb, 1.0);
    }
    if (mode == 16u) {
        alpha = clamp((combined.a - d.a) / (1.0 - d.a), 0.0, 1.0);
    }
    return vec4f(combined.rgb - d.rgb * (1.0 - alpha), alpha);
}
)wgsl"_str;
} // namespace vui::gpu
