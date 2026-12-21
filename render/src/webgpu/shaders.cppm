module vui.render:webgpu.shaders;
import :webgpu.filters;
import vui;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::gpu {
constexpr auto common_shader = R"wgsl(
struct Item {
    origin: vec4f, axes: vec4f, color: vec4f, radii: vec4f,
    shape: vec4f, clip: vec4f, mask: vec4f,
    a: vec4f, b: vec4f, c: vec4f, d: vec4f, e: vec4f, f: vec4f, margin: vec4f,
}
struct Varyings {
    @builtin(position) position: vec4f,
    @location(0) point: vec2f,
    @location(1) uv: vec2f,
    @location(2) @interpolate(flat) index: u32,
}
@group(0) @binding(0) var<storage, read> items: array<Item>;
@group(0) @binding(1) var<storage, read> masks: array<u32>;
@group(0) @binding(2) var<storage, read> data: array<vec4f>;

@vertex fn vs_main(@builtin(vertex_index) id: u32, @builtin(instance_index) index: u32) -> Varyings {
    let rect = items[index];
    let corner = array<vec2f, 6>(vec2f(0,0), vec2f(1,0), vec2f(0,1),
                            vec2f(0,1), vec2f(1,0), vec2f(1,1))[id];
    let uv = mix(-rect.margin.xy, vec2f(1)+rect.margin.zw, corner);
    let p = rect.origin.xy + rect.axes.xy * uv.x + rect.axes.zw * uv.y;
    return Varyings(vec4f(p / rect.origin.zw * vec2f(2,-2) + vec2f(-1,1), 0, 1), p, uv, index);
}
fn encode_rgb(value: vec3f) -> vec3f {
    let rgb = clamp(value, vec3f(0), vec3f(1));
    return select(12.92 * rgb, 1.055 * pow(rgb, vec3f(1.0/2.4)) - 0.055, rgb > vec3f(0.0031308));
}
fn decode_rgb(rgb: vec3f) -> vec3f {
    return select(rgb / 12.92, pow((rgb + 0.055) / 1.055, vec3f(2.4)), rgb > vec3f(0.04045));
}
fn axis_aligned(axes: vec4f) -> bool {
    return all(axes.yz == vec2f(0)) || all(axes.xw == vec2f(0));
}
fn rect_alpha(p: vec2f, lo: vec2f, hi: vec2f, px: vec2f) -> f32 {
    let overlap = min(min(p - lo, hi - p) + 0.5 * px, hi - lo);
    let alpha = saturate(overlap / px);
    return alpha.x * alpha.y;
}
fn clip_alpha(v: Varyings, item: Item) -> f32 {
    let px = max(fwidth(v.point), vec2f(1e-6));
    if (item.mask.z == 0.0) {
        return rect_alpha(v.point,item.clip.xy,item.clip.zw,px);
    }
    if (any(v.point < item.clip.xy) || any(v.point >= item.clip.zw)) { return 0.0; }
    let p = vec2u(v.position.xy) - vec2u(item.mask.xy);
    let word = masks[u32(item.mask.w) + p.y * u32(item.mask.z) + p.x / 4u];
    return unpack4x8unorm(word)[p.x % 4u];
}
fn sdf(p: vec2f, size: vec2f, radii: vec4f, ellipse: bool) -> f32 {
    let halfSize = max(0.5 * size, vec2f(1e-6));
    if (ellipse) {
        let u = p / halfSize;
        let norm = length(u);
        if (norm == 0.0) { return -min(halfSize.x,halfSize.y); }
        return max(max(abs(p.x)-halfSize.x, abs(p.y)-halfSize.y),
                   norm * (norm-1.0) / max(length(u/halfSize), 1e-7));
    }
    let r = select(select(radii.x, radii.y, p.x > 0.0), select(radii.w, radii.z, p.x > 0.0), p.y > 0.0);
    let q = abs(p) - halfSize + r;
    return min(max(q.x,q.y),0.0) + length(max(q,vec2f(0))) - r;
}
fn coverage(d: f32) -> f32 { return saturate(0.5 - d / max(fwidth(d), 1e-5)); }
fn box_alpha(p: vec2f, size: vec2f, radii: vec4f, aligned: bool, fallback: f32) -> f32 {
    let px = max(fwidth(p),vec2f(1e-6));
    if (aligned && all(radii == vec4f(0))) {
        return rect_alpha(p,-0.5 * size,0.5 * size,px);
    }
    return fallback;
}
fn shape_alpha(v: Varyings, item: Item) -> f32 {
    let p = (v.uv - 0.5) * item.shape.xy;
    let alpha = coverage(sdf(p,item.shape.xy,item.radii,item.shape.z == 1.0));
    return box_alpha(p,item.shape.xy,item.radii,item.shape.z == 0.0 && axis_aligned(item.axes),alpha);
}
fn sample_color(value: vec4f, flags: vec4f) -> vec4f {
    let rgb = select(value.rgb, decode_rgb(value.rgb), flags.x > 0.5);
    return vec4f(select(rgb, rgb * value.a, flags.y == 1.0), select(value.a, 1.0, flags.y == 2.0));
}
fn read_pixel(tex: texture_2d<f32>, p: vec2i, flags: vec4f) -> vec4f {
    let pixel = clamp(p, vec2i(0), vec2i(textureDimensions(tex))-1);
    return sample_color(textureLoad(tex,pixel,0),flags);
}
fn linear_input(tex: texture_2d<f32>, uv: vec2f, flags: vec4f) -> vec4f {
    let pos = uv * vec2f(textureDimensions(tex)) - 0.5;
    let p = vec2i(floor(pos));
    let fraction = fract(pos);
    let top = mix(read_pixel(tex,p,flags),read_pixel(tex,p+vec2i(1,0),flags),fraction.x);
    let bottom = mix(read_pixel(tex,p+vec2i(0,1),flags),read_pixel(tex,p+vec2i(1,1),flags),fraction.x);
    return mix(top,bottom,fraction.y);
}
fn source_uv(uv: vec2f, rect: vec4f, extent: vec2u, restrict_source: bool) -> vec2f {
    let point = rect.xy + saturate(uv) * rect.zw;
    if (!restrict_source) { return point; }
    let halfExtent = max(vec2f(0), abs(rect.zw) * 0.5 - 0.5 / vec2f(extent));
    let center = rect.xy + rect.zw * 0.5;
    return clamp(point, center - halfExtent, center + halfExtent);
}
)wgsl"_str;

constexpr auto shapes_shader = R"wgsl(
fn gradient_color(p: vec2f, item: Item) -> vec4f {
    if (item.shape.w == 0.0) { return item.color; }
    let header = u32(item.shape.w) - 1u;
    let x = data[header];
    let y = data[header+1u];
    let g = data[header+2u];
    let opts = data[header+3u];
    let base = header+4u;
    let n = u32(opts.x);
    let q = vec2f(dot(x.xyz,vec3f(p,1)),dot(y.xyz,vec3f(p,1)));
    var t = 1.0;
    var average = false;
    var spread = y.w;
    if (x.w == 0.0) {
        let d = dot(g.xy,g.xy);
        if (d > 0.0) { t = dot(q,g.xy) / d; } else { spread = 0.0; }
    } else {
        let dr = g.w - g.z;
        if ((all(g.xy == vec2f(0)) && dr == 0.0) || all(g.zw == vec2f(0))) { return vec4f(0); }
        let a = dot(g.xy,g.xy) - dr*dr;
        let b = -dot(q,g.xy) - g.z*dr;
        let c = dot(q,q) - g.z*g.z;
        if (opts.z != 0.0 && b >= 0.0) {
            average = true;
        } else if (a == 0.0 || opts.z != 0.0) {
            if (b == 0.0) { return vec4f(0); }
            t = -c / (2.0*b);
        } else {
            let delta = fma(-a,c,b*b);
            if (delta < 0.0) { return vec4f(0); }
            let root = sqrt(delta);
            let z = -b - select(-root,root,b >= 0.0);
            let l = z/a;
            let r = select(l,c/z,z != 0.0);
            t = max(l,r);
            if (fma(t,dr,g.z) < 0.0) { t = min(l,r); }
        }
        if (fma(t,dr,g.z) < 0.0) { return vec4f(0); }
    }
    if (spread == 1.0) { t = fract(t); }
    if (spread == 2.0) { t = 1.0 - abs(fract(t*0.5)*2.0-1.0); }
    t = saturate(t);
    var lo = 0u;
    var hi = n;
    while (lo < hi) {
        let mid = (lo + hi) / 2u;
        if (data[base + mid*2u+1u].x <= t) { lo = mid+1u; } else { hi = mid; }
    }
    var color = data[base];
    if (average) { color = data[base + n*2u]; }
    else if (lo == n) { color = data[base+(n-1u)*2u]; }
    else if (lo > 0u) {
        let i = base + lo*2u;
        let start = data[i-1u].x;
        color = mix(data[i-2u],data[i],(t-start)/(data[i+1u].x-start));
    }
    if (opts.y != 0.0) { color = vec4f(decode_rgb(color.rgb),color.a); }
    return item.color * vec4f(color.rgb*color.a,color.a);
}

fn wave(x: f32, item: Item) -> vec3f {
    let inv = 2.0 / item.b.w;
    let cycle = x * inv + 2.0 * item.a.w;
    let t = fract(cycle);
    let h = select(4.0,-4.0,fract(floor(cycle)*0.5) != 0.0) * item.b.z;
    return vec3f(h*t*(1.0-t), h*(1.0-2.0*t)*inv, -2.0*h*inv*inv);
}
fn distance_to_shape(v: Varyings, item: Item) -> f32 {
    let p = v.uv * item.shape.xy;
    if (item.shape.z == 3.0) {
        let offset = p - vec2f(item.b.y, item.b.z + item.b.y);
        var x = clamp(offset.x,0.0,item.b.x);
        for (var i=0; i<3; i++) {
            let curve = wave(x,item);
            let dy = curve.x-offset.y;
            x = clamp(x-(x-offset.x+dy*curve.y)/max(0.5,1.0+curve.y*curve.y+dy*curve.z),0.0,item.b.x);
        }
        return length(offset - vec2f(x,wave(x,item).x))-item.b.y;
    }
    if (item.shape.z >= 4.0) {
        let origin = select(item.b.xy, vec2f(3.0*item.a.y), item.a.z > 0.0);
        return sdf(p-origin-0.5*item.b.zw,item.b.zw,item.radii,item.shape.z == 5.0);
    }
    return sdf(p-item.shape.xy*0.5,item.shape.xy,item.radii,item.shape.z == 1.0);
}
@fragment fn fs_main(v: Varyings) -> @location(0) vec4f {
    let item = items[v.index];
    let clip = clip_alpha(v,item);
    let d = distance_to_shape(v,item);
    let aa = max(fwidth(d),1e-5);
    let p = (v.uv-0.5)*item.shape.xy;
    let aligned = axis_aligned(item.axes);
    let rect = aligned && item.shape.z == 0.0;
    let inner_size = item.shape.xy-2.0*item.a.x;
    let occluder = v.uv*item.shape.xy-item.b.xy-0.5*item.b.zw;
    var alpha = box_alpha(p,item.shape.xy,item.radii,rect,saturate(0.5-d/aa));
    let inner = box_alpha(p,inner_size,item.c,rect,coverage(sdf(p,inner_size,item.c,item.shape.z == 1.0)));
    let occ = box_alpha(occluder,item.b.zw,item.radii,aligned && item.shape.z == 4.0,
                        coverage(sdf(occluder,item.b.zw,item.radii,item.shape.z == 5.0)));
    if (item.shape.z == 2.0) { alpha = 1.0; }
    if (item.a.x > 0.0) { alpha = max(0.0,alpha-inner); }
    if (item.shape.z >= 4.0) {
        let x = clamp(d / max(item.a.y,1e-6),-3.0,3.0);
        let tail = 1.0/(1.0+exp(1.5957691*(x+0.044715*x*x*x)));
        alpha = mix(alpha,saturate((tail-0.001213)/0.997574),saturate(2.0*item.a.y/aa));
        if (item.a.z > 0.0) { alpha *= 1.0-occ; }
    }
    if (alpha * clip <= 0.0) { return vec4f(0); }
    return gradient_color(v.point,item) * (alpha * clip);
}
)wgsl"_str;

constexpr auto image_shader = R"wgsl(
@fragment fn fs_main(v: Varyings) -> @location(0) vec4f {
    let item = items[v.index];
    let clip = clip_alpha(v,item);
    let uv = v.uv;
    let mapped = item.e.xy + v.uv.x*item.e.zw + v.uv.y*item.f.xy;
    let texcoord = select(source_uv(uv,item.a,textureDimensions(tex0),item.b.z != 0.0),mapped,item.d.w != 0.0);
    let value = textureSampleBias(tex0,samp0,texcoord,item.b.w);
    let p = v.uv - 0.5;
    let sweep = fract((atan2(p.y,p.x)-item.c.x)*item.c.y / 6.2831853);
    var alpha = select(0.0,1.0,sweep <= item.c.z);
    let edges = u32(item.c.w);
    let pixel = max(fwidth(v.uv),vec2f(1e-6));
    let left = saturate(0.5 + v.uv/pixel);
    let right = saturate(0.5 + (1.0-v.uv)/pixel);
    if ((edges & 1u) != 0u) { alpha *= left.x; }
    if ((edges & 2u) != 0u) { alpha *= left.y; }
    if ((edges & 4u) != 0u) { alpha *= right.x; }
    if ((edges & 8u) != 0u) { alpha *= right.y; }
    var color = sample_color(value,item.b);
    if (item.d.z != 0.0) { color = linear_input(tex0,texcoord,item.b); }
    return color * item.color * (alpha * clip);
}
)wgsl"_str;

constexpr auto fullscreen_vertex = R"wgsl(
@vertex fn vs_present(@builtin(vertex_index) id: u32) -> @builtin(position) vec4f {
    let p = array<vec2f,3>(vec2f(-1,-1),vec2f(3,-1),vec2f(-1,3))[id];
    return vec4f(p,0,1);
}
)wgsl"_str;

constexpr auto present_shader = R"wgsl(
fn gaussian_cdf(value: f32) -> f32 {
    let a = abs(value);
    let t = 1.0 / (1.0+0.2316419*a);
    let tail = 0.3989422804 * exp(-0.5*a*a) * t *
        (0.31938153+t*(-0.356563782+t*(1.781477937+t*(-1.821255978+t*1.330274429))));
    return select(1.0-tail,tail,value < 0.0);
}
fn corner_cutout(p: vec2f, r: f32) -> f32 {
    if (r <= 0.0 || p.x < -3.0 || p.x > r+3.0) { return 0.0; }
    let start_y = max(0.0,p.y-3.0);
    let dy = (min(r,p.y+3.0)-start_y)/8.0;
    if (dy <= 0.0) { return 0.0; }
    let left = gaussian_cdf(-p.x);
    var sum = 0.0;
    for (var i=0; i<8; i++) {
        let y = start_y + (f32(i)+0.5)*dy;
        let width = r-sqrt(max(0.0,r*r-(r-y)*(r-y)));
        sum += exp(-0.5*(y-p.y)*(y-p.y))*(gaussian_cdf(width-p.x)-left);
    }
    return 0.3989422804 * dy * sum;
}
fn shadow_coverage(p: vec2f, size: vec2f, radii: vec4f) -> f32 {
    let q = size-p;
    let box = (gaussian_cdf(q.x)-gaussian_cdf(-p.x))*(gaussian_cdf(q.y)-gaussian_cdf(-p.y));
    let cutout = corner_cutout(p,radii.x)+corner_cutout(vec2f(q.x,p.y),radii.y)
               + corner_cutout(q,radii.z)+corner_cutout(vec2f(p.x,q.y),radii.w);
    return saturate(box-cutout);
}
@fragment fn fs_main(@builtin(position) pos: vec4f) -> @location(0) vec4f {
    let item = items[0];
    let uv = (pos.xy-item.a.xy)/item.a.zw;
    let p = (uv-0.5)*item.shape.xy;
    let value = textureSampleLevel(tex0,samp0,uv,0.0);
    let mask = box_alpha(p,item.shape.xy,item.radii,true,coverage(sdf(p,item.shape.xy,item.radii,false)));
    let alpha = value.a * mask;
    let rgb = encode_rgb(value.rgb / max(value.a,1e-6)) * alpha;
    let sigma = item.b.y;
    if (sigma <= 0.0 || mask >= 1.0) { return vec4f(rgb,alpha); }
    let spread = item.b.z;
    let radii = select(item.radii,item.radii+spread,item.radii>vec4f(0));
    let point = uv*item.shape.xy+spread-vec2f(0,item.b.x);
    let shadow = shadow_coverage(point/sigma,(item.shape.xy+2.0*spread)/sigma,radii/sigma);
    return vec4f(rgb,alpha+item.b.w*shadow*(1.0-mask)*(1.0-alpha));
}
)wgsl"_str;

constexpr auto backdrop_shader = R"wgsl(
@fragment fn fs_main(v: Varyings) -> @location(0) vec4f {
    let item = items[v.index];
    let mask = clip_alpha(v,item) * shape_alpha(v,item);
    let uv = v.point / item.origin.zw;
    let blurred = textureSampleLevel(tex0,samp0,uv,0.0);
    let original = textureSampleLevel(tex1,samp1,uv,0.0);
    let srgb = item.color.z != 0.0;
    return fx_output(mix(fx_input(original,srgb),fx_input(blurred,srgb),mask * item.color.a),srgb);
}
)wgsl"_str;

enum class Shader { Shape,
                    Image,
                    Filter,
                    Composite,
                    Effect,
                    Replace,
                    BackdropBlur,
                    Present };

void effect_shader(String &code, const EffectProgram &program, bool replace) {
    const auto layout = program.layout();
    const auto count = (layout.params_bytes + 15) / 16;
    code.push_str(rstd::format("var<private> vui_params: array<vec4f, {}>;\n", count ? count : 1).as_str());
    code.push_str("var<private> vui_base: u32;\n"_str);
    for (Index i {}; i < layout.sampler_count; ++i) {
        code.push_str(rstd::format("fn vui_sample_{}(uv: vec2f) -> vec4f {{\n", i).as_str());
        code.push_str(rstd::format("  let n = vui_base + {}u;\n", 2 * i).as_str());
        code.push_str(rstd::format("  let p = source_uv(uv, data[n], textureDimensions(tex{}), true);\n", i).as_str());
        code.push_str(rstd::format("  if (data[n+1u].z != 0.0) {{ return linear_input(tex{},p,data[n+1u]); }}\n", i).as_str());
        code.push_str(rstd::format("  return sample_color(textureSampleLevel(tex{}, samp{}, p, 0.0),data[n+1u]);\n", i, i).as_str());
        code.push_str("}\n"_str);
    }
    code.push_str(program.wgsl());
    code.push_str(R"wgsl(
@fragment fn fs_main(v: Varyings) -> @location(0) vec4f {
    let item = items[v.index];
    let clip = clip_alpha(v,item) * shape_alpha(v,item);
    vui_base = u32(item.a.x);
)wgsl"_str);
    for (Index i {}; i < count; ++i)
        code.push_str(rstd::format("  vui_params[{}] = data[vui_base + {}u];\n", i, 2 * layout.sampler_count + i).as_str());
    for (Index i {}; i < layout.sampler_count; ++i)
        code.push_str(rstd::format("  _ = vui_sample_{}(v.uv);\n", i).as_str());
    code.push_str("  let result = "_str);
    code.push_str(program.entry_point());
    code.push_str("(item.b.xy + v.uv*item.b.zw);\n"_str);
    if (replace) {
        code.push_str(rstd::format("  let original = textureSampleLevel(tex{},samp{},v.point / item.origin.zw,0.0);\n",
                                   layout.sampler_count,
                                   layout.sampler_count)
                          .as_str());
        code.push_str("  return mix(original,result,clip);\n}\n"_str);
    } else {
        code.push_str("  return result * clip;\n}\n"_str);
    }
}

auto shader_source(Shader kind, const Option<EffectProgram> &effect) -> String {
    auto code = String::make(common_shader);
    const Index count = effect ? effect->layout().sampler_count + Index(kind == Shader::Replace) : kind == Shader::Shape                             ? 0
                                                                                               : kind == Shader::BackdropBlur                        ? 2
                                                                                               : kind == Shader::Composite || kind == Shader::Filter ? 3
                                                                                                                                                     : 1;
    for (Index i {}; i < count; ++i) {
        code.push_str(rstd::format("@group(0) @binding({}) var tex{}: texture_2d<f32>;\n", 3 + 2 * i, i).as_str());
        code.push_str(rstd::format("@group(0) @binding({}) var samp{}: sampler;\n", 4 + 2 * i, i).as_str());
    }
    switch (kind) {
    case Shader::Shape:
        code.push_str(shapes_shader);
        break;
    case Shader::Image:
        code.push_str(image_shader);
        break;
    case Shader::Present:
        code.push_str(fullscreen_vertex);
        code.push_str(present_shader);
        break;
    case Shader::BackdropBlur:
        code.push_str(filter_colors);
        code.push_str(backdrop_shader);
        break;
    case Shader::Effect:
    case Shader::Replace:
        effect_shader(code, *effect, kind == Shader::Replace);
        break;
    case Shader::Composite:
    case Shader::Filter:
        code.push_str(filter_colors);
        code.push_str(filter_shader);
        code.push_str(R"wgsl(
@fragment fn fs_main(v: Varyings) -> @location(0) vec4f {
    let item = items[v.index];
    let clip = clip_alpha(v,item);
)wgsl"_str);
        code.push_str(kind == Shader::Filter ? "    return filter_color(v,item) * clip;\n}\n"_str : "    return composite_color(v,item) * clip;\n}\n"_str);
        break;
    }
    return code;
}
}
