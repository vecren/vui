module;
#include <rstd/macro.hpp>
module vui.svg;
import :picture;
import vui;

using namespace rstd::prelude;

namespace vui::svg {
namespace {
auto point(vecsvg::Point value) -> Point { return { value.x, value.y }; }
auto transform(vecsvg::Transform value) -> Transform { return { value.a, value.b, value.c, value.d, value.e, value.f }; }
auto opacity_tint(float value) -> Color { return { value, value, value, value }; }
auto rect(vecsvg::Rect value) -> Rect { return { value.x, value.y, value.width, value.height }; }
auto rule(vecsvg::FillRule value) -> PathFillRule {
    return value == vecsvg::FillRule::EvenOdd ? PathFillRule::EvenOdd : PathFillRule::NonZero;
}
auto layer_space(vecsvg::GradientInterpolation value) -> LayerColorSpace {
    return value == vecsvg::GradientInterpolation::Srgb ? LayerColorSpace::Srgb : LayerColorSpace::LinearRgb;
}

auto spread(vecsvg::GradientSpread value) -> GradientSpread {
    switch (value) {
    case vecsvg::GradientSpread::Pad:
        return GradientSpread::Pad;
    case vecsvg::GradientSpread::Repeat:
        return GradientSpread::Repeat;
    case vecsvg::GradientSpread::Reflect:
        return GradientSpread::Reflect;
    }
}

auto blend(vecsvg::BlendMode value) -> LayerBlend {
    constexpr LayerBlend modes[] { LayerBlend::Normal, LayerBlend::Multiply, LayerBlend::Screen, LayerBlend::Overlay, LayerBlend::Darken, LayerBlend::Lighten, LayerBlend::ColorDodge, LayerBlend::ColorBurn, LayerBlend::HardLight, LayerBlend::SoftLight, LayerBlend::Difference, LayerBlend::Exclusion, LayerBlend::Hue, LayerBlend::Saturation, LayerBlend::Color, LayerBlend::Luminosity, LayerBlend::PlusLighter };
    return modes[unsigned(value)];
}

auto prepare_filter(const vecsvg::FilterGraph &graph) -> Result<LayerFilter, UiError> {
    Vec<FilterStep> steps;
    steps.reserve(graph.steps.len());
    constexpr FilterKind kinds[] { FilterKind::Blur, FilterKind::Offset, FilterKind::ColorMatrix, FilterKind::Flood, FilterKind::Composite, FilterKind::Blend };
    constexpr FilterComposite operators[] { FilterComposite::Over, FilterComposite::In, FilterComposite::Out, FilterComposite::Atop, FilterComposite::Xor, FilterComposite::Arithmetic };
    for (const auto &source : graph.steps) {
        auto color = Color::from_srgba(float(source.color.r), float(source.color.g), float(source.color.b), float(source.color.a));
        if (color.is_err())
            return Err(color.unwrap_err());
        FilterStep step { .kind = kinds[unsigned(source.kind)],
                          .input = Index(source.input.to_primitive()),
                          .input2 = Index(source.input2.to_primitive()),
                          .x = source.x,
                          .y = source.y,
                          .color = color.unwrap(),
                          .blend = blend(source.blend),
                          .composite = operators[unsigned(source.composite)],
                          .srgb = source.kind != vecsvg::FilterKind::Offset &&
                                  source.interpolation == vecsvg::GradientInterpolation::Srgb };
        for (unsigned i = 0; i < 20; ++i)
            step.matrix[i] = float(source.matrix[i]);
        for (unsigned i = 0; i < 4; ++i)
            step.arithmetic[i] = float(source.coefficients[i]);
        steps.push(rstd::move(step));
    }
    return LayerFilter::create(steps.as_slice());
}

auto verb(vecsvg::PathVerb value) -> PathVerb {
    switch (value) {
    case vecsvg::PathVerb::Move:
        return PathVerb::Move;
    case vecsvg::PathVerb::Line:
        return PathVerb::Line;
    case vecsvg::PathVerb::Quadratic:
        return PathVerb::Quadratic;
    case vecsvg::PathVerb::Cubic:
        return PathVerb::Cubic;
    case vecsvg::PathVerb::Close:
        return PathVerb::Close;
    }
}

auto stroke_style(const vecsvg::Stroke &value) -> PathStroke {
    PathStroke style { .width = value.width, .miter_limit = value.miter_limit, .non_scaling = value.non_scaling };
    switch (value.cap) {
    case vecsvg::LineCap::Butt:
        style.cap = StrokeCap::Butt;
        break;
    case vecsvg::LineCap::Round:
        style.cap = StrokeCap::Round;
        break;
    case vecsvg::LineCap::Square:
        style.cap = StrokeCap::Square;
        break;
    }
    switch (value.join) {
    case vecsvg::LineJoin::Miter:
        style.join = StrokeJoin::Miter;
        break;
    case vecsvg::LineJoin::Round:
        style.join = StrokeJoin::Round;
        break;
    case vecsvg::LineJoin::Bevel:
        style.join = StrokeJoin::Bevel;
        break;
    }
    return style;
}

auto stroke_dash(slice<vecsvg::GradientLength> values, vecsvg::GradientLength offset, vecsvg::Size viewport)
    -> Result<StrokeDash, UiError> {
    Vec<StrokeDashValue> intervals;
    intervals.reserve(values.len());
    for (auto length : values)
        intervals.push({ length.resolve_diagonal(viewport), !length.percentage });
    auto dash = StrokeDash::create(intervals.as_slice(), { offset.resolve_diagonal(viewport), !offset.percentage });
    if (dash.is_err())
        return Err(dash.unwrap_err() == PathError::Limit ? UiError::Limit : UiError::InvalidValue);
    return Ok(dash.unwrap());
}
}

auto Picture::Paint::base_color(Color current) const -> Color {
    return kind == vecsvg::PaintKind::CurrentColor ? current : color;
}

auto Picture::Data::brush(const Paint &paint, vecsvg::Rect bounds, vecsvg::Size viewport, Color current) const
    -> Result<Option<GradientPaint>, UiError> {
    const auto &source = document.gradients()[paint.gradient];
    const auto &prepared = stops[paint.gradient];
    if (prepared.is_empty())
        return Ok(Option<GradientPaint> {});
    const auto geometry = source.resolve(bounds, viewport);
    if (!geometry)
        return Ok(Option<GradientPaint> {});

    Vec<GradientStop> colors;
    colors.reserve(prepared.len());
    for (const auto &stop : prepared) {
        auto value = stop.value;
        if (stop.current_color)
            value.color = current;
        colors.push(rstd::move(value));
    }
    const auto interpolation = source.interpolation == vecsvg::GradientInterpolation::LinearRgb
                                   ? GradientInterpolation::LinearRgb
                                   : GradientInterpolation::Srgb;
    const auto mode = spread(source.spread);
    const auto start = point(geometry->start), end = point(geometry->end);
    auto gradient = geometry->kind == vecsvg::GradientKind::Linear
                        ? Gradient::linear(start, end, colors.as_slice(), mode, interpolation)
                    : geometry->end_radius == 0
                        ? Gradient::linear(end, end, colors.as_slice(), mode, interpolation)
                        : Gradient::radial(start, geometry->start_radius, end, geometry->end_radius, colors.as_slice(), mode, interpolation);
    if (gradient.is_err())
        return Err(gradient.unwrap_err());
    return Ok(Some(GradientPaint { gradient.unwrap(), transform(geometry->transform), opacity_tint(paint.opacity) }));
}

auto Picture::intrinsic_size() const -> Option<Size> {
    auto size = data_->document.viewport().intrinsic_size();
    if (!size)
        return None();
    Size result { size->width, size->height };
    return result.valid() ? Some(result) : Option<Size> {};
}

auto Picture::geometry(usize index, Rect target) const -> Result<ShapeGeometry, UiError> {
    if (index >= data_->shapes.len())
        return Err(UiError::InvalidId);
    if (!target.valid())
        return Err(UiError::InvalidValue);
    const auto placement = data_->document.viewport().placement({ target.x, target.y, target.width, target.height });
    const auto &shape = data_->shapes[index];
    const auto mapping = transform(placement.mapping) * shape.transform;
    if (!mapping.valid())
        return Err(UiError::InvalidValue);
    const auto size = shape.user_viewport ? *shape.user_viewport : placement.user_size;
    auto style = data_->stroke(shape, size);
    if (style.is_err())
        return Err(style.unwrap_err());
    return Ok(ShapeGeometry { shape.path, mapping, shape.rule, style.unwrap() });
}

static auto prepare_path(slice<vecsvg::PathCommand> source, MemoryVector<PathCommand> &commands) -> Result<Path, UiError> {
    commands.clear();
    commands.reserve(source.len());
    for (const auto &command : source)
        commands.push({ verb(command.verb), point(command.end), point(command.control1), point(command.control2) });
    auto path = Path::create(commands.as_slice());
    if (path.is_err())
        return Err(path.unwrap_err() == PathError::Limit ? UiError::Limit : UiError::InvalidValue);
    return Ok(path.unwrap());
}

auto prepare_path(slice<vecsvg::PathCommand> source) -> Result<Path, UiError> {
    MemoryVector<PathCommand> commands { memory_allocator(MemoryKind::DisplayList) };
    return prepare_path(source, commands);
}

auto prepare(const vecsvg::Document &document) -> Result<Picture, UiError> {
    auto paint = [](const vecsvg::Paint &source) -> Result<Picture::Paint, UiError> {
        const auto color = source.color;
        auto value = Color::from_srgba(float(color.r), float(color.g), float(color.b));
        if (value.is_err())
            return Err(value.unwrap_err());
        const auto opacity = source.kind == vecsvg::PaintKind::Color ? source.opacity * color.a : source.opacity;
        return Ok(Picture::Paint { value.unwrap(), float(opacity), source.kind, source.gradient, source.pattern });
    };
    auto allocator = memory_allocator(MemoryKind::DisplayList);
    MemoryVector<MemoryVector<Picture::Stop>> stops { allocator.clone() };
    stops.reserve(document.gradients().len());
    for (const auto &gradient : document.gradients()) {
        MemoryVector<Picture::Stop> prepared { allocator.clone() };
        prepared.reserve(gradient.stops.len());
        for (const auto &stop : gradient.stops) {
            auto color = paint(stop.paint);
            if (color.is_err())
                return Err(color.unwrap_err());
            const auto value = color.unwrap();
            prepared.push({ { stop.offset, value.color, value.opacity }, value.kind == vecsvg::PaintKind::CurrentColor });
        }
        stops.push(rstd::move(prepared));
    }
    MemoryVector<PathCommand> commands { allocator.clone() };
    auto make_path = [&](slice<vecsvg::PathCommand> source) -> Result<Path, UiError> {
        return prepare_path(source, commands);
    };
    MemoryVector<PathClip> clips { allocator.clone() };
    clips.reserve(document.clips().len());
    auto prepare_clip = [&](const vecsvg::ClipNode &clip) -> Result<PathClip, UiError> {
        switch (clip.kind) {
        case vecsvg::ClipKind::Empty:
            return Ok(PathClip::empty());
        case vecsvg::ClipKind::Path: {
            auto path = make_path(clip.path.as_slice());
            if (path.is_err())
                return Err(path.unwrap_err());
            return PathClip::path(path.unwrap(), rule(clip.rule), transform(clip.transform));
        }
        case vecsvg::ClipKind::Union:
            return PathClip::unite(clips[clip.left], clips[clip.right]);
        case vecsvg::ClipKind::Intersect:
            return PathClip::intersect(clips[clip.left], clips[clip.right]);
        }
    };
    for (const auto &source : document.clips()) {
        auto clip = prepare_clip(source);
        if (clip.is_err())
            return Err(clip.unwrap_err());
        clips.push(clip.unwrap());
    }
    MemoryVector<Option<LayerFilter>> filters { allocator.clone() };
    filters.reserve(document.filters().len());
    for (const auto &source : document.filters()) {
        if (source.steps.is_empty()) {
            filters.push(Option<LayerFilter> {});
            continue;
        }
        auto filter = prepare_filter(source);
        if (filter.is_err())
            return Err(filter.unwrap_err());
        filters.push(Some(filter.unwrap()));
    }
    MemoryVector<LayerPaint> layers { allocator.clone() };
    layers.reserve(document.layers().len());
    for (const auto &source : document.layers()) {
        auto mask = source.mask == vecsvg::MaskMode::Luminance ? MaskMode::Luminance
                    : source.mask == vecsvg::MaskMode::Alpha   ? MaskMode::Alpha
                                                               : MaskMode::None;
        layers.push({ .opacity = source.opacity,
                      .blend = blend(source.blend),
                      .mask = mask,
                      .filter = source.filter && filters[*source.filter] ? Some(LayerFilter(*filters[*source.filter]))
                                                                         : Option<LayerFilter> {},
                      .region = source.region ? Some(rect(*source.region)) : Option<Rect> {},
                      .effect_transform = transform(source.transform),
                      .blend_space = source.blend == vecsvg::BlendMode::Normal ? LayerColorSpace::LinearRgb : layer_space(source.blend_space),
                      .mask_space = layer_space(source.mask_space) });
    }
    auto source = document.shapes();
    MemoryVector<Picture::Shape> shapes { allocator.clone() };
    shapes.reserve(source.len());
    for (const auto &shape : source) {
        auto path = make_path(shape.path.as_slice());
        if (path.is_err())
            return Err(path.unwrap_err());
        auto fill = paint(shape.fill);
        auto stroke = paint(shape.stroke.paint);
        if (fill.is_err() || stroke.is_err())
            return Err(UiError::InvalidValue);
        auto style = stroke_style(shape.stroke);
        style.path_length = shape.path_length;
        auto pending_dash = shape.stroke.dash;
        if (pending_dash) {
            const auto intervals = document.dashes()[*pending_dash].intervals.as_slice();
            bool relative = shape.stroke.dash_offset.percentage;
            for (const auto value : intervals)
                relative |= value.percentage;
            if (shape.user_viewport || !relative) {
                auto dash = stroke_dash(intervals, shape.stroke.dash_offset, shape.user_viewport ? *shape.user_viewport : vecsvg::Size {});
                if (dash.is_err())
                    return Err(dash.unwrap_err());
                style.dashes = Some(dash.unwrap());
                pending_dash = None();
            }
        }
        shapes.push({ path.unwrap(), transform(shape.transform), shape.bounds, shape.user_viewport, fill.unwrap(), rule(shape.fill_rule), stroke.unwrap(), rstd::move(style), pending_dash, shape.stroke.dash_offset });
    }
    return Ok(Picture(rstd::sync::Arc<Picture::Data>::make_in(rstd::move(allocator),
                                                              Picture::Data { document, rstd::move(shapes), rstd::move(stops), rstd::move(clips), rstd::move(layers) })));
}

auto Picture::Data::stroke(const Shape &shape, vecsvg::Size viewport) const -> Result<PathStroke, UiError> {
    auto result = shape.style.clone();
    if (!shape.dash)
        return Ok(rstd::move(result));
    auto dash = stroke_dash(document.dashes()[*shape.dash].intervals.as_slice(), shape.dash_offset, viewport);
    if (dash.is_err())
        return Err(dash.unwrap_err());
    result.dashes = Some(dash.unwrap());
    return Ok(rstd::move(result));
}

auto Picture::Data::tile(Canvas &canvas, const Paint &paint, const Shape &shape, const PathStroke *stroke_style,
                         vecsvg::Size viewport, Color current, Index depth, Index &tiles) const
    -> Result<empty, UiError> {
    if (depth >= 16)
        return Err(UiError::Limit);
    const auto &pattern = document.patterns()[paint.pattern];
    const auto map_to_shape = transform(pattern.transform);
    const auto inverse = map_to_shape.inverse();
    const auto width = pattern.size.width, height = pattern.size.height;
    if (!inverse || width <= 0 || height <= 0 || pattern.draws.is_empty())
        return Ok(empty {});

    auto bounds = rect(shape.bounds);
    if (stroke_style)
        bounds = stroke_style->bounds(bounds, canvas.local_transform());
    const Point corners[] { inverse->map({ bounds.x, bounds.y }), inverse->map({ bounds.x + bounds.width, bounds.y }), inverse->map({ bounds.x, bounds.y + bounds.height }), inverse->map({ bounds.x + bounds.width, bounds.y + bounds.height }) };
    auto left = corners[0].x, top = corners[0].y, right = left, bottom = top;
    for (const auto corner : corners) {
        left = rstd::cmp::min(left, corner.x);
        top = rstd::cmp::min(top, corner.y);
        right = rstd::cmp::max(right, corner.x);
        bottom = rstd::cmp::max(bottom, corner.y);
    }
    const auto first_x = f64(left / width).floor().to_primitive(), first_y = f64(top / height).floor().to_primitive();
    const auto columns = f64(right / width).ceil().to_primitive() - first_x;
    const auto rows = f64(bottom / height).ceil().to_primitive() - first_y;
    constexpr Index max_tiles = 4096;
    if (!finite(first_x) || !finite(first_y) || !finite(columns) || !finite(rows) || rows < 0 || columns < 0 ||
        rows * columns > max_tiles - tiles)
        return Err(UiError::Limit);
    if (rows == 0 || columns == 0)
        return Ok(empty {});
    tiles += Index(rows * columns);

    canvas.save();
    if (!stroke_style)
        canvas.clip_path(shape.path, shape.rule);
    canvas.save_layer({ .opacity = paint.opacity, .mask = stroke_style ? MaskMode::Alpha : MaskMode::None });
    auto drawn = Result<empty, UiError>(Ok(empty {}));
    for (Index row {}; row < Index(rows) && drawn.is_ok(); ++row) {
        for (Index column {}; column < Index(columns) && drawn.is_ok(); ++column) {
            canvas.save();
            canvas.transform(map_to_shape *
                             Transform { 1, 0, 0, 1, (first_x + column) * width, (first_y + row) * height });
            canvas.clip(vui::Shape::rectangle({ 0, 0, width, height }));
            const auto tile_viewport = pattern.user_viewport ? *pattern.user_viewport : viewport;
            drawn = draw_ops(canvas, pattern.draws.as_slice(), tile_viewport, current, depth + 1, tiles);
            canvas.restore();
        }
    }
    if (stroke_style) {
        canvas.begin_layer_mask();
        canvas.stroke_path(shape.path, Color { 1, 1, 1, 1 }, *stroke_style);
    }
    canvas.restore();
    canvas.restore();
    return drawn;
}

auto Picture::Data::draw_ops(Canvas &canvas, slice<vecsvg::DrawCommand> commands, vecsvg::Size viewport, Color current,
                             Index depth, Index &tiles) const -> Result<empty, UiError> {
    Vec<bool> pending_masks;
    for (usize i {}; i < commands.len(); ++i) {
        auto command = commands[i];
        float opacity = 1;
        // A single solid paint can absorb group opacity. Fill and stroke together must composite first.
        if (command.kind == vecsvg::DrawKind::BeginLayer && i + usize(2) < commands.len() &&
            commands[i + usize(1)].kind == vecsvg::DrawKind::Shape && commands[i + usize(2)].kind == vecsvg::DrawKind::EndLayer) {
            const auto &source = document.layers()[command.index];
            const auto &single = shapes[commands[i + usize(1)].index];
            const bool fill = single.fill.kind != vecsvg::PaintKind::None;
            const bool stroke = single.stroke.kind != vecsvg::PaintKind::None && single.style.width > 0;
            const auto kind = fill ? single.fill.kind : single.stroke.kind;
            if (source.opacity < 1 && source.blend == vecsvg::BlendMode::Normal && !source.clip && !source.filter &&
                !source.region && source.mask == vecsvg::MaskMode::None && fill != stroke &&
                (kind == vecsvg::PaintKind::Color || kind == vecsvg::PaintKind::CurrentColor)) {
                opacity = float(source.opacity);
                command = commands[i + usize(1)];
                i += usize(2);
            }
        }
        switch (command.kind) {
        case vecsvg::DrawKind::BeginLayer: {
            const auto &source = document.layers()[command.index];
            const auto &layer = layers[command.index];
            canvas.save();
            if (source.clip)
                canvas.clip_path(clips[*source.clip]);
            canvas.save_layer(layer);
            pending_masks.push(layer.mask != MaskMode::None);
            continue;
        }
        case vecsvg::DrawKind::BeginMask:
            canvas.begin_layer_mask();
            pending_masks[pending_masks.len() - usize(1)] = false;
            continue;
        case vecsvg::DrawKind::EndLayer:
            canvas.restore();
            canvas.restore();
            (void)pending_masks.pop();
            continue;
        case vecsvg::DrawKind::Shape:
        case vecsvg::DrawKind::Fill:
        case vecsvg::DrawKind::Stroke:
            break;
        }

        const auto &shape = shapes[command.index];
        const auto size = shape.user_viewport ? *shape.user_viewport : viewport;
        canvas.save();
        canvas.transform(shape.transform);
        auto apply = [&](const Paint &paint, const PathStroke *style) -> Result<empty, UiError> {
            if (paint.kind == vecsvg::PaintKind::None || paint.opacity == 0)
                return Ok(empty {});
            if (paint.kind == vecsvg::PaintKind::Pattern)
                return tile(canvas, paint, shape, style, size, current, depth, tiles);
            auto record = [&](auto brush) {
                if (style)
                    canvas.stroke_path(shape.path, rstd::move(brush), *style);
                else
                    canvas.fill_path(shape.path, rstd::move(brush), shape.rule);
            };
            if (paint.kind == vecsvg::PaintKind::Gradient) {
                auto gradient = brush(paint, shape.bounds, size, current);
                if (gradient.is_err())
                    return Err(gradient.unwrap_err());
                if (auto value = gradient.unwrap())
                    record(rstd::move(value).unwrap());
            } else {
                const auto color = paint.base_color(current).modulate(opacity_tint(paint.opacity * opacity));
                if (color.a > 0)
                    record(color);
            }
            return Ok(empty {});
        };
        auto painted =
            command.kind != vecsvg::DrawKind::Stroke ? apply(shape.fill, nullptr) : Result<empty, UiError>(Ok(empty {}));
        if (painted.is_ok() && command.kind != vecsvg::DrawKind::Fill && shape.style.width > 0 &&
            shape.stroke.kind != vecsvg::PaintKind::None) {
            auto style = stroke(shape, size);
            if (style.is_err())
                painted = Err(style.unwrap_err());
            else
                painted = apply(shape.stroke, &*style);
        }
        canvas.restore();
        if (painted.is_err()) {
            while (auto pending = pending_masks.pop()) {
                if (*pending)
                    canvas.begin_layer_mask();
                canvas.restore();
                canvas.restore();
            }
            return painted;
        }
    }
    return Ok(empty {});
}

auto rasterize_icon(const Picture &picture, Index extent, DrawOptions options) -> Result<cpu::Surface, UiError> {
    if (!extent)
        return Err(UiError::InvalidValue);
    auto list = rstd_try(record(picture, { 0, 0, Scalar(extent), Scalar(extent) }, options));
    return cpu::Surface::render_paths(list, { extent, extent }).map_err([](auto error) {
        return error.kind == cpu::ErrorKind::Limit ? UiError::Limit : UiError::PaintFailed;
    });
}

auto draw(Canvas &canvas, const Picture &picture, Rect target, DrawOptions options) -> Result<empty, UiError> {
    if (!target.valid() || !options.current_color.valid())
        return Err(UiError::InvalidValue);
    const auto &viewport = picture.data_->document.viewport();
    const auto placement = viewport.placement({ target.x, target.y, target.width, target.height });
    if (!placement.drawable)
        return Ok(empty {});
    const auto mapping = transform(placement.mapping);
    if (!mapping.valid())
        return Err(UiError::InvalidValue);

    canvas.save();
    canvas.clip(Shape::rectangle(target));
    canvas.transform(mapping);
    Index tiles {};
    auto painted = picture.data_->draw_ops(canvas, picture.data_->document.draws(), placement.user_size, options.current_color, 0, tiles);
    canvas.restore();
    return painted;
}

auto record(const Picture &picture, Rect target, DrawOptions options) -> Result<DisplayList, UiError> {
    DisplayListRecorder recorder;
    rstd_try(draw(recorder, picture, target, options));
    return rstd::move(recorder).finish().map_err([](auto) {
        return UiError::PaintFailed;
    });
}
}
