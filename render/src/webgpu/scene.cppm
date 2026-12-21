module;
#include <rstd/macro.hpp>
module vui.render:webgpu.scene;
import :common.batch;
import :common.blocks;
import :common.memory;
import :common.stats;
import :common.visibility;
import :common.filter;
import :common.image;
import :webgpu.geometry;
import :webgpu.layers;
import :webgpu.passes;
import :webgpu.shaders;
import :webgpu.text;
import :webgpu.textures;
import :webgpu.visibility;
import vui;
import vrento;
import rstd;
import wasmto;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace wasmto::web;
using wasmto::JsError;

namespace vui::gpu {
namespace wg = vrento::webgpu;
using rstd::cmp::min;
using rstd::cmp::max;

struct Row {
    float x {}, y {}, z {}, w {};
    Row() = default;
    Row(Scalar a, Scalar b, Scalar c, Scalar d) : x(float(a)), y(float(b)), z(float(c)), w(float(d)) {}
    static auto rgba(Color c) -> Row { return { c.r, c.g, c.b, c.a }; }
    static auto corners(CornerRadii r) -> Row { return { r.top_left, r.top_right, r.bottom_right, r.bottom_left }; }
    static auto uv(detail::TextureUv value) -> Row { return { value.u, value.v, value.du, value.dv }; }
    static auto word(GradientWord value) -> Row { return { value.value[0], value.value[1], value.value[2], value.value[3] }; }
};
struct Item {
    Row origin, axes, color, radii, shape, clip, mask, a, b, c, d, e, f, margin;
};
static_assert(sizeof(Item) == 224);

struct LocalItem {
    Transform transform;
    Index clip;
    Index shape { no_clip };
    usize raster_hint { usize::MAX };
};

struct LocalShape {
    Item item;
    Point corner;
};

struct WebDrawBlock : detail::BlockState {
    MemoryVector<LocalItem> items = detail::cache_vector<LocalItem>();
    MemoryVector<LocalShape> shapes = detail::cache_vector<LocalShape>();
};
using WebDrawCache = detail::DrawBlocks<WebDrawBlock>;

struct FrameEncoder {
    const wg::DeviceSession &device;
    WebDrawCache &blocks;
    Geometry &geometry;
    TextRasterizer &text;
    Textures &textures;
    LayerFrame<Item> &retained;
    Vec<ImageResidentResult> &resident_results;
    Size size;
    PixelSize pixels;
    Scalar sx, sy;
    Vec<Item> items;
    MemoryVector<gpu::GradientWord> constants { memory_allocator(MemoryKind::RenderFrame) };
    Vec<Layer> layers;
    Vec<ImageSlot> outputs;
    rstd::collections::HashMap<Serial, Index> resident_tickets;
    DrawStats stats {};

    auto full() const -> Rect { return { 0, 0, size.width, size.height }; }
    auto canvas() const -> Coverage { return { { 0, 0, size.width, size.height } }; }
    auto quad(Rect rect, Transform t, Coverage coverage, Color color = { 1, 1, 1, 1 }) const -> Item {
        const auto p = t.map({ rect.x, rect.y });
        const auto bounds = coverage.bounds;
        return {
            { p.x, p.y, size.width, size.height },
            { t.a * rect.width, t.b * rect.width, t.c * rect.height, t.d * rect.height },
            Row::rgba(color),
            {},
            { rect.width, rect.height, 0, 0 },
            { bounds.left, bounds.top, bounds.right, bounds.bottom },
            { Scalar(coverage.x.to_primitive()), Scalar(coverage.y.to_primitive()), Scalar(coverage.stride.to_primitive()), Scalar(coverage.offset.to_primitive()) }
        };
    }
    static void outline(Item &item, Shape shape) {
        item.radii = Row::corners(shape.radii);
        item.shape.z = shape.kind == ShapeKind::Ellipse ? 1 : 0;
    }
    // Map the one-pixel antialiasing footprint back to normalized quad coordinates.
    auto margin(const Row &axes, unsigned edges) const -> Row {
        const auto det = __builtin_fabs(Scalar(axes.x) * axes.w - Scalar(axes.y) * axes.z);
        if (!det)
            return {};
        const auto x = (__builtin_fabs(axes.w) / sx + __builtin_fabs(axes.z) / sy) / det;
        const auto y = (__builtin_fabs(axes.y) / sx + __builtin_fabs(axes.x) / sy) / det;
        return { (edges & 1) ? x : 0., (edges & 2) ? y : 0., (edges & 4) ? x : 0., (edges & 8) ? y : 0. };
    }
    auto visible(const Item &item) -> bool {
        namespace test = detail::visibility;
        const auto result = test::web_cull(item.origin, item.axes, item.margin, item.clip, pixels);
        stats.surface_culled += result == test::Cull::Surface;
        stats.clip_culled += result == test::Cull::Clip;
        return result == test::Cull::Keep;
    }
    void emit(Layer &layer, Item item, Material material) {
        if (material.kind == Shader::BackdropBlur || material.kind == Shader::Effect || material.kind == Shader::Replace)
            item.margin = margin(item.axes, unsigned(ImageEdges::All));
        layer.add(rstd::move(material), items.len().as_cast<u32>());
        items.push(rstd::move(item));
    }
    auto finish(Layer &layer) -> ImageSlot {
        const auto index = layers.len();
        layers.push(rstd::move(layer));
        layer = Layer { pixels };
        return { index };
    }
    auto intermediate(Item item, Material material, PixelSize extent) -> ImageSlot {
        Layer pass { extent };
        emit(pass, rstd::move(item), rstd::move(material));
        return finish(pass);
    }
    static auto image_material(Sample sample, ImageBlend blend = ImageBlend::SourceOver) -> Material {
        Material mat { Shader::Image, blend };
        mat.samples.push(rstd::move(sample));
        return mat;
    }
    static void image_params(Item &item, Row uv = { 0, 0, 1, 1 }) {
        item.a = uv;
        item.c = { 0, 1, 1, 0 };
    }

    // Split before sampling a destination. Successive draws target a distinct graph image.
    auto snapshot(Layer &layer) -> ImageSlot {
        auto previous = finish(layer);
        auto copy = quad(full(), {}, canvas());
        image_params(copy);
        emit(layer, copy, image_material({ previous, ImageSampling::Nearest }));
        return previous;
    }
    auto paint(Item &item, const Option<GradientPaint> &gradient, Transform t) -> Result<empty, JsError> {
        if (gradient) {
            item.color = Row::rgba(gradient->modulation);
            item.shape.w = rstd_try(gpu::encode_gradient(constants, gradient->gradient, t * gradient->transform, usize(1 << 24)),
                                    Err(wg::error(_e.name)));
        }
        return Ok(empty {});
    }
    void image(Layer &layer, const TextureInput &input, Rect destination, Rect source, Transform t, Coverage clip,
               Color tint, ImageSampling sampling, ImageBlend blend, ImageEdges edges = ImageEdges::All,
               bool clamp = false, ImageRadialFill radial = {}, bool culled = false) {
        const auto &mapping = input.mapping;
        if (!mapping.width || !mapping.height || tint.a == 0 || radial.amount <= 0)
            return;
        auto item = quad(destination, t, clip, tint);
        item.a = Row::uv(mapping.uv(source));
        item.b = { mapping.decode_srgb ? 1. : 0., Scalar(mapping.shader_alpha()), clamp ? 1. : 0., input.options.mip_bias };
        item.c = { radial.start_angle, radial.clockwise ? 1. : -1., radial.amount, Scalar(unsigned(edges)) };
        item.d.z = mapping.needs_manual_linear(sampling) ? 1 : 0;
        if (item.c.w != 0)
            item.margin = margin(item.axes, unsigned(item.c.w));
        if (!culled && !visible(item))
            return;
        layer.add(image_material({ input.slot, sampling, input.options }, blend), items.len().as_cast<u32>());
        items.push(rstd::move(item));
    }
    void bitmap(Layer &layer, const auto &draw, const TextureInput &input, const detail::ResolvedDraw &at, Coverage clip, bool culled) {
        image(layer, input, at.image_destination(draw, sx, sy), draw.source, at.transform, clip, draw.tint, draw.sampling, draw.blend, draw.edges, draw.clamp_source, draw.radial, culled);
    }

    auto filter(Item item, ImageSlot source, ImageSlot other) -> ImageSlot {
        Material mat { Shader::Filter };
        mat.samples.push({ source });
        mat.samples.push({ other });
        return intermediate(item, rstd::move(mat), pixels);
    }
    auto blur(ImageSlot source, Point dx, Point dy, Item dest, bool backdrop, bool srgb, Row mirror = {}) -> Result<ImageSlot, JsError> {
        const auto kernel = detail::BlurKernel::make(dx, dy);
        if (!kernel)
            return Err(wg::error("Invalid WebGPU filter radius"_str));
        const auto &vertical = kernel->axes[1];
        if (kernel->axes[0].sigma == 0 && vertical.sigma == 0) {
            dest.a.x = float(FilterKind::Offset);
            return Ok(filter(dest, source, source));
        }
        for (unsigned axis {}; axis < 2; ++axis) {
            const auto &pass = kernel->axes[axis];
            if (pass.sigma == 0)
                continue;
            auto item = !axis && vertical.sigma > 0 ? quad(full(), {}, canvas()) : dest;
            if (backdrop && !axis && vertical.sigma > 0) {
                const auto margin = (vertical.radius + 1) / sy;
                item = quad({ dest.origin.x, dest.origin.y - margin, dest.shape.x, dest.shape.y + 2 * margin }, {}, canvas());
            }
            item.a = { backdrop ? 8. : 0., 0, srgb ? 1. : 0., 0 };
            item.d = mirror;
            item.color = { pass.direction.x, pass.direction.y, pass.sigma, pass.radius };
            source = filter(item, source, source);
        }
        return Ok(rstd::move(source));
    }
    auto filtered(ImageSlot source, const auto &draw) -> Result<ImageSlot, JsError> {
        if (draw.filter->precision() == FilterPrecision::Float16)
            return Err(wg::error("WebGPU layer filters do not support float16 targets"_str));
        if (draw.filter->steps().len() > usize(LayerFilter::max_steps))
            return Err(wg::error("WebGPU layer filter exceeds the pass limit"_str));
        ImageSlot slots[LayerFilter::max_steps + 2] { source };
        bool has_alpha {};
        Index next = 2;
        auto resolve = [&](Index input) {
            if (input == 1 && !has_alpha) {
                auto alpha = quad(full(), {}, canvas());
                alpha.a.x = 7;
                slots[1] = filter(alpha, source, source);
                has_alpha = true;
            }
            return slots[input];
        };
        const auto t = draw.effect_transform;
        const detail::FilterSpace space { t, sx, sy };
        for (const auto &step : draw.filter->steps()) {
            auto region = step.region ? step.region : draw.region;
            auto item = region ? quad(*region, t, canvas()) : quad(full(), {}, canvas());
            auto first = step.kind == FilterKind::Flood ? source : resolve(step.input);
            auto second = first;
            item.a = { Scalar(unsigned(step.kind)), 0, step.srgb ? 1. : 0., 0 };
            switch (step.kind) {
            case FilterKind::Shader:
                return Err(wg::error("WebGPU does not support custom layer shaders"_str));
            case FilterKind::Blur:
                slots[next++] = rstd_try(blur(first, space.pixel_vector(step.x, 0), space.pixel_vector(0, step.y), item, false, step.srgb));
                continue;
            case FilterKind::Offset: {
                auto offset = space.pixel_vector(step.x, step.y);
                item.b = { offset.x, offset.y, 0, 0 };
                break;
            }
            case FilterKind::Flood:
                item.color = Row::rgba(step.color);
                break;
            case FilterKind::ColorMatrix: {
                const auto matrix = detail::FilterMatrix::from(step);
                item.c = Row::word(matrix.rows[0]);
                item.d = Row::word(matrix.rows[1]);
                item.e = Row::word(matrix.rows[2]);
                item.f = Row::word(matrix.rows[3]);
                item.radii = Row::word(matrix.bias);
                break;
            }
            case FilterKind::Merge:
            case FilterKind::Blend:
            case FilterKind::Composite:
                second = resolve(step.input2);
                item.a.y = float(detail::filter_operator(step));
                item.color = { step.arithmetic[0], step.arithmetic[1], step.arithmetic[2], step.arithmetic[3] };
                break;
            }
            slots[next++] = filter(item, first, second);
        }
        return Ok(ImageSlot(slots[next - 1]));
    }
    auto composite(Layer &layer, const auto &draw, Transform t, Coverage clip) -> Result<empty, JsError> {
        if (draw.opacity <= 0 || clip.empty())
            return Ok(empty {});
        auto source = outputs[usize(draw.source_pass)];
        if (draw.filter)
            source = rstd_try(filtered(source, draw));
        auto item = quad(full(), t, clip);
        const bool backdrop = draw.blend != LayerBlend::Normal || draw.blend_space == LayerColorSpace::Srgb;
        if (!backdrop && draw.mask == MaskMode::None) {
            item.color = { draw.opacity, draw.opacity, draw.opacity, draw.opacity };
            image_params(item);
            emit(layer, item, image_material({ source }));
        } else {
            const auto destination = backdrop ? snapshot(layer) : source;
            Material mat { Shader::Composite };
            mat.samples.push({ source });
            mat.samples.push({ draw.mask == MaskMode::None ? source : outputs[usize(draw.mask_pass)] });
            mat.samples.push({ destination });
            item.color.w = float(draw.opacity);
            item.a = { Scalar(unsigned(draw.blend)), Scalar(unsigned(draw.mask)), Scalar(unsigned(draw.blend_space)), Scalar(unsigned(draw.mask_space)) };
            emit(layer, item, rstd::move(mat));
        }
        return Ok(empty {});
    }

    auto resolution(Size logical, Scalar factor, Index limit) const -> PixelSize {
        const auto bound = Scalar(min(limit, device.max_extent().to_primitive()));
        const auto x = logical.width * sx, y = logical.height * sy;
        const auto scale = min(factor, bound / max(x, y));
        auto extent = [&](Scalar value) {
            return Index(max(1., f64(value * scale).ceil().to_primitive()));
        };
        return { extent(x), extent(y) };
    }
    auto capture(ImageSlot source, Rect bounds, Transform t, BackdropCapture capture, Row &uv) -> ImageSlot {
        auto rect = Rect { bounds.x - capture.padding_x, bounds.y - capture.padding_y, bounds.width + 2 * capture.padding_x, bounds.height + 2 * capture.padding_y };
        auto origin = t.map({ rect.x, rect.y });
        auto copy = quad(full(), {}, canvas());
        image_params(copy);
        copy.d.w = 1;
        copy.e = { origin.x / size.width, origin.y / size.height, t.a * rect.width / size.width, t.b * rect.width / size.height };
        copy.f = { t.c * rect.height / size.width, t.d * rect.height / size.height, 0, 0 };
        uv = { capture.padding_x / rect.width, capture.padding_y / rect.height, bounds.width / rect.width, bounds.height / rect.height };
        const auto w = f64(t.a).hypot(f64(t.b)).to_primitive();
        const auto h = f64(t.c).hypot(f64(t.d)).to_primitive();
        auto extent = resolution({ rect.width * w, rect.height * h }, capture.scale == EffectScale::Full ? 1 : .5, capture.max_extent);
        return intermediate(copy, image_material({ source }), extent);
    }

    void effect_input(Material &mat, Sample sample, Row uv = { 0, 0, 1, 1 }, Row flags = {}) {
        mat.samples.push(rstd::move(sample));
        constants.push({ { uv.x, uv.y, uv.z, uv.w } });
        constants.push({ { flags.x, flags.y, flags.z, flags.w } });
    }
    auto effect_material(const EffectProgram &program, const EffectParams &params, Item &item, Material mat)
        -> Result<Material, JsError> {
        if (!params.matches(program) || mat.samples.len() != usize(program.layout().sampler_count))
            return Err(wg::error("Invalid WGSL effect bindings"_str));
        auto bytes = params.bytes();
        if (constants.len() + usize(64) >= usize(1 << 24))
            return Err(wg::error("WebGPU effect data limit exceeded"_str));
        item.a.x = float((constants.len() - mat.samples.len() * usize(2)).to_primitive());
        for (usize i {}; i < bytes.len(); i += usize(16)) {
            gpu::GradientWord word {};
            __builtin_memcpy(word.value, bytes.as_raw_ptr() + i.to_primitive(), min(usize(16), bytes.len() - i).to_primitive());
            constants.push(rstd::move(word));
        }
        mat.program = Some(EffectProgram(program));
        return Ok(rstd::move(mat));
    }
    auto effect(Layer &layer, const auto &draw, Transform t, Coverage clip) -> Result<empty, JsError> {
        auto shape = draw.shape.normalized();
        auto item = quad(shape.bounds, t, clip);
        outline(item, shape);
        item.b = { 0, 0, 1, 1 };
        Material mat { Shader::Effect };
        ImageSlot original {};
        if (draw.backdrop) {
            original = snapshot(layer);
            auto config = *draw.backdrop;
            auto image = capture(original, shape.bounds, t, { config.padding_x, config.padding_y, config.scale }, item.b);
            effect_input(mat, { image });
        }
        for (const auto &input : draw.inputs) {
            auto texture = rstd_try(input.source.is_Image() ? textures.image(device, input.source.as_Image().data)
                                                            : textures.external(device, input.source.as_Frame().frame));
            const auto &mapping = texture.mapping;
            effect_input(mat, { texture.slot, input.sampling, texture.options }, Row::uv(mapping.uv(input.source_pixels)), { mapping.decode_srgb ? 1. : 0., Scalar(mapping.shader_alpha()), mapping.needs_manual_linear(input.sampling) ? 1. : 0., 0 });
        }
        auto material = rstd_try(effect_material(draw.program, draw.params, item, rstd::move(mat)));
        if (draw.backdrop) {
            material.kind = Shader::Replace;
            material.samples.push({ original, ImageSampling::Nearest });
        }
        emit(layer, item, rstd::move(material));
        return Ok(empty {});
    }
    auto backdrop(Layer &layer, const auto &draw, Transform t, Coverage clip) -> Result<empty, JsError> {
        auto shape = draw.mask.normalized();
        auto config = draw.effect.capture();
        Row uv;
        auto original = snapshot(layer);
        ImageSlot images[max_backdrop_passes + 1] { capture(original, shape.bounds, t, config, uv) };
        Index next = 1;
        for (const auto &pass : draw.effect.passes()) {
            const bool final = pass.resolution == Size {};
            auto item = final ? quad(shape.bounds, t, clip) : quad(full(), {}, canvas());
            if (final)
                outline(item, shape);
            item.b = final ? uv : Row { 0, 0, 1, 1 };
            Material mat { Shader::Effect };
            for (Index i {}; i < pass.inputs.count(); ++i)
                effect_input(mat, { images[pass.inputs[i]] });
            auto material = rstd_try(effect_material(pass.program, pass.params, item, rstd::move(mat)));
            if (final) {
                material.kind = Shader::Replace;
                material.samples.push({ original, ImageSampling::Nearest });
                emit(layer, item, rstd::move(material));
            } else
                images[next++] = intermediate(item, rstd::move(material), resolution(pass.resolution, 1, config.max_extent));
        }
        return Ok(empty {});
    }
    auto collect(Layer &layer, const detail::ResolvedDraw &at, usize &hint, bool culled = false)
        -> Result<empty, JsError> {
        const auto &draw = at.draw;
        const auto t = at.transform;
        if (draw.is_Composite())
            return composite(layer, draw.as_Composite(), t, rstd_try(geometry.clip(at.clip)));
        if (draw.is_Path()) {
            const auto &d = draw.as_Path();
            auto clip = rstd_try(geometry.path(d, t, at.clip));
            if (clip.empty())
                return Ok(empty {});
            auto b = clip.bounds;
            auto item = quad({ b.left, b.top, b.right - b.left, b.bottom - b.top }, {}, clip, d.color);
            item.shape.z = 2;
            rstd_try(paint(item, d.gradient, t));
            emit(layer, item, { Shader::Shape });
        } else if (draw.is_Text()) {
            const auto &d = draw.as_Text();
            auto clip = rstd_try(geometry.clip(at.clip));
            if (clip.empty())
                return Ok(empty {});
            const auto to_pixels = Transform { sx, 0, 0, sy } * t;
            const auto scale = to_pixels.max_scale();
            if (scale <= 0)
                return Ok(empty {});
            auto raster = rstd_try(text.rasterize(d.layout, d.color, d.colors, d.effects, scale, hint));
            if (raster) {
                auto texture = rstd_try(textures.image(device, raster->image));
                auto dest = raster->bounds;
                dest.x += d.origin.x;
                dest.y += d.origin.y;
                const auto density = raster->image.density();
                if (__builtin_fabs(to_pixels.a - density) < 1e-6 && __builtin_fabs(to_pixels.d - density) < 1e-6)
                    dest = image_raster_destination(dest, t, sx, sy);
                image(layer, texture, dest, { 0, 0, Scalar(texture.mapping.width), Scalar(texture.mapping.height) }, t, clip, d.tint, ImageSampling::Linear, ImageBlend::SourceOver, ImageEdges::None, false, {}, culled);
            }
        } else if (draw.is_Image()) {
            const auto &d = draw.as_Image();
            auto clip = rstd_try(geometry.clip(at.clip));
            if (!clip.empty() || d.data.retain_on_gpu()) {
                auto texture = rstd_try(textures.image(device, d.data));
                bitmap(layer, d, texture, at, clip, culled);
            }
        } else if (draw.is_ResidentImage()) {
            const auto &d = draw.as_ResidentImage();
            auto clip = rstd_try(geometry.clip(at.clip));
            auto texture = rstd_try(textures.resident(d.image));
            detail::record_resident(resident_tickets, resident_results, { d.ticket, d.image.id(), texture.mapping.width > 0 });
            bitmap(layer, d, texture, at, clip, culled);
        } else if (draw.is_External()) {
            const auto &d = draw.as_External();
            auto clip = rstd_try(geometry.clip(at.clip));
            if (!clip.empty()) {
                auto input = rstd_try(textures.external(device, d.frame));
                image(layer, input, d.destination, d.source, t, clip, d.tint, d.sampling, d.blend);
            }
        } else if (draw.is_BackdropBlur()) {
            const auto &d = draw.as_BackdropBlur();
            auto clip = rstd_try(geometry.clip(at.clip));
            if (clip.empty() || !t.is_invertible() || d.sigma <= 0)
                return Ok(empty {});
            auto shape = d.mask.normalized();
            const auto bounds = geometry::map_bounds(shape.bounds, t);
            auto area = bounds.intersect(clip.bounds);
            if (area.empty())
                return Ok(empty {});
            const Rect domain { area.left - 1 / sx, area.top - 1 / sy, area.right - area.left + 2 / sx, area.bottom - area.top + 2 / sy };
            auto source = snapshot(layer);
            Row mirror;
            if (d.options.mirror) {
                const auto left = max(0., bounds.left * sx), top = max(0., bounds.top * sy);
                mirror = { left, top, max(1., min(bounds.right * sx, Scalar(pixels.width)) - left), max(1., min(bounds.bottom * sy, Scalar(pixels.height)) - top) };
            }
            auto blurred = rstd_try(blur(source, { d.sigma * sx, 0 }, { 0, d.sigma * sy }, quad(domain, {}, canvas()), true, d.options.color_space == LayerColorSpace::Srgb, mirror));
            auto item = quad(shape.bounds, t, clip);
            outline(item, shape);
            item.color.z = d.options.color_space == LayerColorSpace::Srgb;
            item.color.w = float(d.options.opacity);
            Material mat { Shader::BackdropBlur };
            mat.samples.push({ blurred, ImageSampling::Nearest });
            mat.samples.push({ source, ImageSampling::Nearest });
            emit(layer, item, rstd::move(mat));
        } else if (draw.is_Effect()) {
            const auto &d = draw.as_Effect();
            auto clip = rstd_try(geometry.clip(at.clip));
            if (!clip.empty() && !d.shape.empty() && t.is_invertible())
                return effect(layer, d, t, clip);
        } else if (draw.is_BackdropEffect()) {
            const auto &d = draw.as_BackdropEffect();
            auto clip = rstd_try(geometry.clip(at.clip));
            if (!clip.empty() && !d.mask.empty() && t.is_invertible())
                return backdrop(layer, d, t, clip);
        } else {
            return Err(wg::error("Unknown Vui frame draw"_str));
        }
        return Ok(empty {});
    }

    auto prepare_shape(const detail::ResolvedDraw &at) const -> LocalShape {
        const auto &draw = at.draw;
        Rect bounds;
        Item item;
        if (draw.is_Shape()) {
            const auto &d = draw.as_Shape();
            const auto shape = detail::ShapeGeometry::resolve(d);
            bounds = shape.outer.bounds;
            item = quad(bounds, at.transform, {}, d.color);
            outline(item, shape.outer);
            item.a.x = float(shape.border);
            item.c = Row::corners(shape.inner);
        } else if (draw.is_LinearWave()) {
            const auto &d = draw.as_LinearWave();
            const auto &wave = d.stroke;
            bounds = wave.bounds();
            item = quad(bounds, at.transform, {}, d.color);
            item.shape.z = 3;
            item.a.w = float(wave.phase);
            item.b = { wave.length, wave.radius, wave.amplitude, wave.wavelength };
        } else {
            const auto &d = draw.as_ShapeShadow();
            bounds = d.bounds;
            item = quad(bounds, at.transform, {}, d.color);
            auto shape = d.shape.normalized();
            outline(item, shape);
            item.shape.z += 4;
            item.a = { 0, d.sigma, d.outer ? 1. : 0., 0 };
            item.b = { shape.bounds.x - d.bounds.x, shape.bounds.y - d.bounds.y, shape.bounds.width, shape.bounds.height };
        }
        item.margin = margin(item.axes, unsigned(ImageEdges::All));
        return { item, { bounds.x, bounds.y } };
    }

    auto place_shape(const LocalShape &shape, const detail::ResolvedDraw &at, bool translated, bool culled)
        -> Result<empty, JsError> {
        auto item = shape.item;
        auto clip = rstd_try(geometry.clip(at.clip));
        if (!culled) {
            if (clip.empty()) {
                ++stats.clip_culled;
                return Ok(empty {});
            }
            if (at.draw.is_Shape()) {
                const auto &draw = at.draw.as_Shape();
                if (draw.shape.empty() || (!draw.gradient && item.color.w == 0))
                    return Ok(empty {});
            }
        }
        if (translated) {
            const auto p = at.transform.map(shape.corner);
            item.origin.x = float(p.x);
            item.origin.y = float(p.y);
        }
        const auto b = clip.bounds;
        item.clip = { b.left, b.top, b.right, b.bottom };
        item.mask = { Scalar(clip.x.to_primitive()), Scalar(clip.y.to_primitive()), Scalar(clip.stride.to_primitive()), Scalar(clip.offset.to_primitive()) };
        if (!culled && !visible(item))
            return Ok(empty {});
        if (at.draw.is_Shape())
            rstd_try(paint(item, at.draw.as_Shape().gradient, at.transform));
        items.push(rstd::move(item));
        return Ok(empty {});
    }

    auto encode_draws(const FramePlan &plan, Index pass, Layer &layer) -> Result<empty, JsError> {
        return plan.for_each_draw_block(pass, [&](slice<FrameDraw> draws, const FrameDrawPlacement &placement, Serial id, slice<ClipInstance> local_clips) -> Result<empty, JsError> {
            auto encode = [&](const detail::ResolvedDraw &at, WebDrawBlock *block) -> Result<empty, JsError> {
                const auto &draw = at.draw;
                const bool shape = draw.is_Shape() || draw.is_LinearWave() || draw.is_ShapeShadow();
                if (block) {
                    LocalItem value { at.transform, at.clip };
                    if (shape) {
                        value.shape = Index(block->shapes.len().to_primitive());
                        block->shapes.push(prepare_shape(at));
                    }
                    if (draw.is_Image() && draw.as_Image().data.retain_on_gpu())
                        block->cache_visibility = false;
                    block->items.push(rstd::move(value));
                    return Ok(empty {});
                }
                ++stats.resolved_items;
                if (!shape) {
                    auto hint = usize::MAX;
                    return collect(layer, at, hint);
                }
                const auto first = items.len();
                rstd_try(place_shape(prepare_shape(at), at, false, false));
                if (items.len() != first)
                    layer.add({ Shader::Shape }, first.as_cast<u32>());
                return Ok(empty {});
            };
            auto replay = [&](WebDrawBlock &block, bool first, bool culled) -> Result<empty, JsError> {
                auto capture = first && !culled && block.cache_visibility
                                   ? detail::RetainedCull::capture(plan.clips(), placement, false)
                                   : None<detail::RetainedCull>();
                const auto surface = stats.surface_culled, clipped = stats.clip_culled;
                const auto count = block.items.len();
                const auto length = culled && !block.cull->all_visible ? block.cull->visible.len() : count;
                auto index = [&](usize n) {
                    return culled && !block.cull->all_visible ? usize(block.cull->visible[n]) : n;
                };
                const bool translated = placement.translation != Point {};
                usize batch {};
                for (usize n {}; n < length;) {
                    const auto begin = items.len();
                    usize run(1);
                    if (culled && batch < block.cull->batches.len() && usize(block.cull->batches[batch].first) == n) {
                        run = usize(block.cull->batches[batch++].count);
                        ++stats.retained_batches;
                        stats.retained_batch_items += run.to_primitive();
                    }
                    const bool shapes = block.items[index(n)].shape != no_clip;
                    for (const auto end = n + run; n < end; ++n) {
                        const auto i = index(n);
                        auto &value = block.items[i];
                        const detail::ResolvedDraw at { draws[i], placement.map_transform(value.transform), placement.map_clip(value.clip), placement.local_text_raster };
                        if (!culled)
                            ++stats.resolved_items;
                        if (shapes)
                            rstd_try(place_shape(block.shapes[usize(value.shape)], at, translated, culled));
                        else
                            rstd_try(collect(layer, at, value.raster_hint, culled));
                        if (capture && items.len() != begin)
                            capture->visible.push(Index(i.to_primitive()));
                    }
                    if (shapes && items.len() != begin)
                        layer.add({ Shader::Shape }, begin.as_cast<u32>(), (items.len() - begin).as_cast<u32>());
                }
                if (capture) {
                    detail::for_each_batch(capture->visible.len(), [&](usize i) -> const LocalItem & {
                        return block.items[usize(capture->visible[i])];
                    },
                                           [](const LocalItem &a, const LocalItem &b) -> detail::BatchMatch {
                                               return { .pipeline = a.shape != no_clip && b.shape != no_clip };
                                           },
                                           [&](usize i, usize size) {
                                               if (size > usize(1))
                                                   capture->batches.push({ Index(i.to_primitive()), Index(size.to_primitive()) });
                                           });
                    capture->finish(count, stats.surface_culled - surface, stats.clip_culled - clipped);
                    block.cull = rstd::move(capture);
                }
                return Ok(empty {});
            };
            return blocks.resolve<JsError>({ draws, placement, id, local_clips }, plan.clips(), true, false, stats, [](const WebDrawBlock &) {
                return true;
            },
                                           encode,
                                           replay);
        });
    }

    auto encode(const FramePlan &plan) -> Result<empty, JsError> {
        auto surface = plan.surface();
        stats.frame = plan.identity();
        blocks.begin({ surface, pixels });
        resident_results.clear();
        resident_tickets.clear();
        geometry.begin(size, pixels, plan.clips());
        textures.begin();
        auto present = quad(full(), {}, canvas());
        present.radii = Row::corners(Shape::rounded_rect(full(), surface.corners).normalized().radii);
        present.a = { 0, 0, Scalar(pixels.width), Scalar(pixels.height) };
        auto extent = pixels;
        if (surface.presentation) {
            auto &config = *surface.presentation;
            extent = config.extent;
            present.a.x = float(config.content_x);
            present.a.y = float(config.content_y);
            if (config.shadow) {
                auto s = *config.shadow;
                present.b = { s.offset_y, s.sigma, s.spread, s.opacity };
            }
        }
        items.push(rstd::move(present));
        outputs.resize_with(plan.pass_count(), [] {
            return ImageSlot {};
        });
        // The present shader applies the surface mask once, after all scene blending.
        const usize first(plan.scene_pass());
        if (first >= plan.pass_count())
            return Err(wg::error("Missing Vui surface layer"_str));
        retained.select(plan, first);
        for (auto n = plan.pass_count(); n > first; --n) {
            const auto id = n - usize(1);
            if (retained.uses[id].hit || (!geometry.has_cached_clips() && !retained.uses[id].source))
                continue;
            rstd_try(plan.for_each_draw(Index(id.to_primitive()), [&](const FrameDraw &draw, const FrameDrawPlacement &at) -> Result<empty, JsError> {
                retained.observe(id, draw);
                if (!geometry.has_cached_clips() || draw.is_Path())
                    return Ok(empty {});
                const auto index = draw.visit([](auto, const auto &item) {
                    return item.clip;
                });
                return geometry.retain_clip(at.map_clip(index));
            }));
        }
        for (auto n = plan.pass_count(); n > first; --n) {
            auto id = n - usize(1);
            Layer layer { pixels };
            if (retained.uses[id].hit) {
                retained.reuse(id, layer, stats);
            } else {
                const auto begin = items.len();
                rstd_try(encode_draws(plan, Index(id.to_primitive()), layer));
                rstd_try(retained.update(id, layer, items.as_slice().subslice(begin, items.len() - begin), stats));
            }
            outputs[id] = finish(layer);
        }
        for (const auto &layer : layers)
            if (!layer.reused)
                layer.draws.record_batches(stats);
        stats.instance_bytes = items.len().to_primitive() * sizeof(Item);
        Layer display { extent };
        Material mat { Shader::Present };
        mat.samples.push({ outputs[first], ImageSampling::Nearest });
        display.add(rstd::move(mat), u32 {});
        layers.push(rstd::move(display));
        if (constants.is_empty())
            constants.push({});
        return Ok(empty {});
    }
};
}
