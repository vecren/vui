module vui.svg;

using namespace rstd::prelude;

namespace vui::svg {
namespace {
auto point(vecsvg::Point value) -> Point { return {value.x, value.y}; }
auto transform(vecsvg::Transform value) -> Transform { return {value.a, value.b, value.c, value.d, value.e, value.f}; }
auto opacity_tint(float value) -> Color { return {value, value, value, value}; }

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
    PathStroke style{.width = value.width, .miter_limit = value.miter_limit};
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
}

auto Picture::Paint::base_color(Color current) const -> Color {
    return kind == vecsvg::PaintKind::CurrentColor ? current : color;
}

auto Picture::Data::brush(const Paint &paint, vecsvg::Rect bounds, vecsvg::Size viewport, Color current) const
    -> Result<Option<GradientPaint>, UiError> {
    const auto &source = document.gradients()[paint.gradient];
    const auto &prepared = stops[paint.gradient];
    if (prepared.is_empty())
        return Ok(Option<GradientPaint>{});
    const auto geometry = source.resolve(bounds, viewport);
    if (!geometry)
        return Ok(Option<GradientPaint>{});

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
                        : Gradient::radial(start, geometry->start_radius, end, geometry->end_radius, colors.as_slice(),
                                           mode, interpolation);
    if (gradient.is_err())
        return Err(gradient.unwrap_err());
    return Ok(Some(GradientPaint{gradient.unwrap(), transform(geometry->transform), opacity_tint(paint.opacity)}));
}

auto Picture::intrinsic_size() const -> Option<Size> {
    auto size = data_->document.viewport().intrinsic_size();
    if (!size)
        return None();
    Size result{size->width, size->height};
    return result.valid() ? Some(result) : Option<Size>{};
}

auto prepare(const vecsvg::Document &document) -> Result<Picture, UiError> {
    auto paint = [](const vecsvg::Paint &source) -> Result<Picture::Paint, UiError> {
        const auto color = source.color;
        auto value = Color::from_srgba(float(color.r), float(color.g), float(color.b));
        if (value.is_err())
            return Err(value.unwrap_err());
        const auto opacity = source.kind == vecsvg::PaintKind::Color ? source.opacity * color.a : source.opacity;
        return Ok(Picture::Paint{value.unwrap(), float(opacity), source.kind, source.gradient});
    };
    Vec<Vec<Picture::Stop>> stops;
    stops.reserve(document.gradients().len());
    for (const auto &gradient : document.gradients()) {
        Vec<Picture::Stop> prepared;
        prepared.reserve(gradient.stops.len());
        for (const auto &stop : gradient.stops) {
            auto color = paint(stop.paint);
            if (color.is_err())
                return Err(color.unwrap_err());
            const auto value = color.unwrap();
            prepared.push({{stop.offset, value.color, value.opacity}, value.kind == vecsvg::PaintKind::CurrentColor});
        }
        stops.push(rstd::move(prepared));
    }
    auto source = document.shapes();
    Vec<Picture::Shape> shapes;
    shapes.reserve(source.len());
    Vec<PathCommand> commands;
    for (const auto &shape : source) {
        commands.clear();
        commands.reserve(shape.path.len());
        for (const auto &command : shape.path)
            commands.push({verb(command.verb), point(command.end), point(command.control1), point(command.control2)});
        auto path = Path::create(commands.as_slice());
        if (path.is_err())
            return Err(path.unwrap_err() == PathError::Limit ? UiError::Limit : UiError::InvalidValue);
        auto fill = paint(shape.fill);
        auto stroke = paint(shape.stroke.paint);
        if (fill.is_err() || stroke.is_err())
            return Err(UiError::InvalidValue);
        auto rule = shape.fill_rule == vecsvg::FillRule::EvenOdd ? PathFillRule::EvenOdd : PathFillRule::NonZero;
        shapes.push({path.unwrap(), transform(shape.transform), shape.bounds, fill.unwrap(), rule, stroke.unwrap(),
                     stroke_style(shape.stroke)});
    }
    return Ok(
        Picture(rstd::sync::Arc<Picture::Data>::make(Picture::Data{document, rstd::move(shapes), rstd::move(stops)})));
}

auto draw(Canvas &canvas, const Picture &picture, Rect target, DrawOptions options) -> Result<empty, UiError> {
    if (!target.valid() || !options.current_color.valid())
        return Err(UiError::InvalidValue);
    const auto &viewport = picture.data_->document.viewport();
    if (target.width == 0 || target.height == 0 || (viewport.width && *viewport.width == 0) ||
        (viewport.height && *viewport.height == 0) ||
        (viewport.view_box && (viewport.view_box->width == 0 || viewport.view_box->height == 0)))
        return Ok(empty{});
    const auto mapping = transform(viewport.mapping({target.x, target.y, target.width, target.height}));
    if (!mapping.valid())
        return Err(UiError::InvalidValue);
    const auto user_size = viewport.user_size({target.width, target.height});

    canvas.save();
    canvas.clip(Shape::rectangle(target));
    canvas.transform(mapping);
    for (const auto &shape : picture.data_->shapes) {
        canvas.save();
        canvas.transform(shape.transform);
        auto apply = [&](const Picture::Paint &paint, auto record) -> Result<empty, UiError> {
            if (paint.kind == vecsvg::PaintKind::None || paint.opacity == 0)
                return Ok(empty{});
            if (paint.kind == vecsvg::PaintKind::Gradient) {
                auto gradient = picture.data_->brush(paint, shape.bounds, user_size, options.current_color);
                if (gradient.is_err())
                    return Err(gradient.unwrap_err());
                if (auto value = gradient.unwrap())
                    record(rstd::move(value).unwrap());
            } else {
                const auto color = paint.base_color(options.current_color).modulate(opacity_tint(paint.opacity));
                if (color.a > 0)
                    record(color);
            }
            return Ok(empty{});
        };
        auto painted =
            apply(shape.fill, [&](auto brush) { canvas.fill_path(shape.path, rstd::move(brush), shape.rule); });
        if (painted.is_ok() && shape.style.width > 0)
            painted = apply(shape.stroke,
                            [&](auto brush) { canvas.stroke_path(shape.path, rstd::move(brush), shape.style); });
        canvas.restore();
        if (painted.is_err()) {
            canvas.restore();
            return painted;
        }
    }
    canvas.restore();
    return Ok(empty{});
}
}
