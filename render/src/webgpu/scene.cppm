module;
#include <rstd/macro.hpp>
module vui.render:webgpu.scene;
import :common.filter;
import :common.image;
import :webgpu.geometry;
import :webgpu.passes;
import :webgpu.shaders;
import :webgpu.text;
import :webgpu.textures;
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

struct FrameEncoder {
    const wg::DeviceSession &device;
    Geometry &geometry;
    TextRasterizer &text;
    Textures &textures;
    Vec<ImageResidentResult> &resident_results;
    Size size;
    PixelSize pixels;
    Scalar sx, sy;
    Vec<Item> items;
    MemoryVector<gpu::GradientWord> constants { memory_allocator(MemoryKind::RenderFrame) };
    Vec<Layer> layers;
    Vec<ImageSlot> outputs;
    rstd::collections::HashMap<Serial, Index> resident_tickets;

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
    void emit(Layer &layer, Item item, Material material) {
        if ((material.kind == Shader::Shape && item.shape.z != 2) || material.kind == Shader::BackdropBlur ||
            material.kind == Shader::Effect || material.kind == Shader::Replace)
            item.margin = margin(item.axes, unsigned(ImageEdges::All));
        else if (material.kind == Shader::Image && item.c.w != 0)
            item.margin = margin(item.axes, unsigned(item.c.w));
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
               bool clamp = false, ImageRadialFill radial = {}) {
        const auto &mapping = input.mapping;
        if (!mapping.width || !mapping.height || tint.a == 0 || radial.amount <= 0)
            return;
        auto item = quad(destination, t, clip, tint);
        item.a = Row::uv(mapping.uv(source));
        item.b = { mapping.decode_srgb ? 1. : 0., Scalar(mapping.shader_alpha()), clamp ? 1. : 0., input.options.mip_bias };
        item.c = { radial.start_angle, radial.clockwise ? 1. : -1., radial.amount, Scalar(unsigned(edges)) };
        item.d.z = mapping.needs_manual_linear(sampling) ? 1 : 0;
        emit(layer, item, image_material({ input.slot, sampling, input.options }, blend));
    }
    void bitmap(Layer &layer, const auto &draw, const TextureInput &input, Transform t, Coverage clip) {
        const auto rect = draw.snap_to_pixel ? image_raster_destination(draw.destination, t, sx, sy) : draw.destination;
        image(layer, input, rect, draw.source, t, clip, draw.tint, draw.sampling, draw.blend, draw.edges, draw.clamp_source, draw.radial);
    }

    auto filter(Item item, ImageSlot source, ImageSlot other) -> ImageSlot {
        Material mat { Shader::Filter };
        mat.samples.push({ source });
        mat.samples.push({ other });
        return intermediate(item, rstd::move(mat), pixels);
    }
    auto blur(ImageSlot source, Point dx, Point dy, Item dest, bool backdrop, bool srgb) -> Result<ImageSlot, JsError> {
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
            item.color = { pass.direction.x, pass.direction.y, pass.sigma, pass.radius };
            source = filter(item, source, source);
        }
        return Ok(rstd::move(source));
    }
    auto filtered(ImageSlot source, const auto &draw) -> Result<ImageSlot, JsError> {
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
        if (draw.blend == LayerBlend::Normal && draw.mask == MaskMode::None) {
            item.color = { draw.opacity, draw.opacity, draw.opacity, draw.opacity };
            image_params(item);
            emit(layer, item, image_material({ source }));
        } else {
            const auto destination = draw.blend == LayerBlend::Normal ? source : snapshot(layer);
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
            effect_input(mat, { texture.slot, input.sampling, texture.options }, Row::uv(mapping.uv(input.source_pixels)),
                         { mapping.decode_srgb ? 1. : 0., Scalar(mapping.shader_alpha()), mapping.needs_manual_linear(input.sampling) ? 1. : 0., 0 });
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
    auto collect(Layer &layer, const FrameDraw &draw, const FrameDrawPlacement &at) -> Result<empty, JsError> {
        auto coverage = [&](const auto &d) {
            return geometry.clip(at.map_clip(d.clip));
        };
        if (draw.is_Composite()) {
            const auto &d = draw.as_Composite();
            auto clip = rstd_try(coverage(d));
            return composite(layer, d, at.map_transform(d.source_to_parent), clip);
        }
        if (draw.is_Shape()) {
            const auto &d = draw.as_Shape();
            auto clip = rstd_try(coverage(d));
            auto shape = d.shape.normalized();
            if (clip.empty() || shape.empty() || (!d.gradient && d.color.a == 0))
                return Ok(empty {});
            auto t = at.map_transform(d.transform);
            auto item = quad(shape.bounds, t, clip, d.color);
            outline(item, shape);
            if (d.border_width > 0) {
                auto inner = shape.inset(d.border_width);
                if (!inner.empty()) {
                    item.a.x = float(d.border_width);
                    item.c = Row::corners(inner.radii);
                }
            }
            rstd_try(paint(item, d.gradient, t));
            emit(layer, item, { Shader::Shape });
        } else if (draw.is_Path()) {
            const auto &d = draw.as_Path();
            auto t = at.map_transform(d.transform);
            auto clip = rstd_try(geometry.path(d, t, at.map_clip(d.clip)));
            if (clip.empty())
                return Ok(empty {});
            auto b = clip.bounds;
            auto item = quad({ b.left, b.top, b.right - b.left, b.bottom - b.top }, {}, clip, d.color);
            item.shape.z = 2;
            rstd_try(paint(item, d.gradient, t));
            emit(layer, item, { Shader::Shape });
        } else if (draw.is_LinearWave()) {
            const auto &d = draw.as_LinearWave();
            auto clip = rstd_try(coverage(d));
            const auto &wave = d.stroke;
            auto item = quad(wave.bounds(), at.map_transform(d.transform), clip, d.color);
            item.shape.z = 3;
            item.a.w = float(wave.phase);
            item.b = { wave.length, wave.radius, wave.amplitude, wave.wavelength };
            emit(layer, item, { Shader::Shape });
        } else if (draw.is_ShapeShadow()) {
            const auto &d = draw.as_ShapeShadow();
            auto clip = rstd_try(coverage(d));
            auto item = quad(d.bounds, at.map_transform(d.transform), clip, d.color);
            auto shape = d.shape.normalized();
            outline(item, shape);
            item.shape.z += 4;
            item.a = { 0, d.sigma, d.outer ? 1. : 0., 0 };
            item.b = { shape.bounds.x - d.bounds.x, shape.bounds.y - d.bounds.y, shape.bounds.width, shape.bounds.height };
            emit(layer, item, { Shader::Shape });
        } else if (draw.is_Text()) {
            const auto &d = draw.as_Text();
            auto clip = rstd_try(coverage(d));
            if (clip.empty())
                return Ok(empty {});
            auto t = at.map_transform(d.transform);
            const auto to_pixels = Transform { sx, 0, 0, sy } * t;
            const auto scale = to_pixels.max_scale();
            if (scale <= 0)
                return Ok(empty {});
            auto raster = rstd_try(text.rasterize(d.layout, d.color, d.colors, d.effects, scale));
            if (raster) {
                auto texture = rstd_try(textures.image(device, raster->image));
                auto dest = raster->bounds;
                dest.x += d.origin.x;
                dest.y += d.origin.y;
                const auto density = raster->image.density();
                if (__builtin_fabs(to_pixels.a - density) < 1e-6 && __builtin_fabs(to_pixels.d - density) < 1e-6)
                    dest = image_raster_destination(dest, t, sx, sy);
                image(layer, texture, dest, { 0, 0, Scalar(texture.mapping.width), Scalar(texture.mapping.height) }, t, clip, d.tint, ImageSampling::Linear, ImageBlend::SourceOver, ImageEdges::None);
            }
        } else if (draw.is_Image()) {
            const auto &d = draw.as_Image();
            auto clip = rstd_try(coverage(d));
            if (!clip.empty() || d.data.retain_on_gpu()) {
                auto texture = rstd_try(textures.image(device, d.data));
                bitmap(layer, d, texture, at.map_transform(d.transform), clip);
            }
        } else if (draw.is_ResidentImage()) {
            const auto &d = draw.as_ResidentImage();
            auto clip = rstd_try(coverage(d));
            auto texture = rstd_try(textures.resident(d.image));
            detail::record_resident(resident_tickets, resident_results, { d.ticket, d.image.id(), texture.mapping.width > 0 });
            bitmap(layer, d, texture, at.map_transform(d.transform), clip);
        } else if (draw.is_External()) {
            const auto &d = draw.as_External();
            auto clip = rstd_try(coverage(d));
            if (!clip.empty()) {
                auto input = rstd_try(textures.external(device, d.frame));
                image(layer, input, d.destination, d.source, at.map_transform(d.transform), clip, d.tint, d.sampling, d.blend);
            }
        } else if (draw.is_BackdropBlur()) {
            const auto &d = draw.as_BackdropBlur();
            auto clip = rstd_try(coverage(d));
            auto t = at.map_transform(d.transform);
            if (clip.empty() || !t.is_invertible() || d.sigma <= 0)
                return Ok(empty {});
            auto shape = d.mask.normalized();
            auto area = geometry::map_bounds(shape.bounds, t).intersect(clip.bounds);
            if (area.empty())
                return Ok(empty {});
            const Rect domain { area.left - 1 / sx, area.top - 1 / sy, area.right - area.left + 2 / sx, area.bottom - area.top + 2 / sy };
            auto source = snapshot(layer);
            auto blurred = rstd_try(blur(source, { d.sigma * sx, 0 }, { 0, d.sigma * sy }, quad(domain, {}, canvas()), true, false));
            auto item = quad(shape.bounds, t, clip);
            outline(item, shape);
            Material mat { Shader::BackdropBlur };
            mat.samples.push({ blurred, ImageSampling::Nearest });
            mat.samples.push({ source, ImageSampling::Nearest });
            emit(layer, item, rstd::move(mat));
        } else if (draw.is_Effect()) {
            const auto &d = draw.as_Effect();
            auto clip = rstd_try(coverage(d));
            auto t = at.map_transform(d.transform);
            if (!clip.empty() && !d.shape.empty() && t.is_invertible())
                return effect(layer, d, t, clip);
        } else if (draw.is_BackdropEffect()) {
            const auto &d = draw.as_BackdropEffect();
            auto clip = rstd_try(coverage(d));
            auto t = at.map_transform(d.transform);
            if (!clip.empty() && !d.mask.empty() && t.is_invertible())
                return backdrop(layer, d, t, clip);
        } else {
            return Err(wg::error("Unknown Vui frame draw"_str));
        }
        return Ok(empty {});
    }

    auto encode(const FramePlan &plan) -> Result<empty, JsError> {
        auto surface = plan.surface();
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
        for (auto n = plan.pass_count(); n > first; --n) {
            rstd_try(plan.for_each_draw(Index(n.to_primitive() - 1), [&](const FrameDraw &draw, const FrameDrawPlacement &at) -> Result<empty, JsError> {
                if (draw.is_Path())
                    return Ok(empty {});
                const auto index = draw.visit([](auto, const auto &item) { return item.clip; });
                return geometry.retain_clip(at.map_clip(index));
            }));
        }
        for (auto n = plan.pass_count(); n > first; --n) {
            auto id = n - usize(1);
            Layer layer { pixels };
            rstd_try(plan.for_each_draw(Index(id.to_primitive()), [&](const FrameDraw &draw, const FrameDrawPlacement &placement) {
                return collect(layer, draw, placement);
            }));
            outputs[id] = finish(layer);
        }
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
