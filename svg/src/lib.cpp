module vui.svg;

using namespace rstd::prelude;

namespace vui::svg {
namespace {
auto point(vecsvg::Point value) -> Point { return {value.x, value.y}; }
auto transform(vecsvg::Transform value) -> Transform { return {value.a, value.b, value.c, value.d, value.e, value.f}; }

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

auto Picture::Paint::resolve(Color current) const -> Color {
    const auto base = kind == vecsvg::PaintKind::CurrentColor ? current : color;
    return {base.r * opacity, base.g * opacity, base.b * opacity, base.a * opacity};
}

auto Picture::intrinsic_size() const -> Option<Size> {
    auto size = data_->viewport.intrinsic_size();
    if (!size)
        return None();
    Size result{size->width, size->height};
    return result.valid() ? Some(result) : Option<Size>{};
}

auto prepare(const vecsvg::Document &document) -> Result<Picture, UiError> {
    auto paint = [](const vecsvg::Paint &source) -> Result<Picture::Paint, UiError> {
        const auto color = source.color;
        auto value = Color::from_srgba(float(color.r), float(color.g), float(color.b), float(color.a));
        if (value.is_err())
            return Err(value.unwrap_err());
        return Ok(Picture::Paint{value.unwrap(), float(source.opacity), source.kind});
    };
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
        shapes.push({path.unwrap(), transform(shape.transform), fill.unwrap(), rule, stroke.unwrap(),
                     stroke_style(shape.stroke)});
    }
    return Ok(Picture(rstd::sync::Arc<Picture::Data>::make(Picture::Data{document.viewport(), rstd::move(shapes)})));
}

auto draw(Canvas &canvas, const Picture &picture, Rect target, DrawOptions options) -> Result<empty, UiError> {
    if (!target.valid() || !options.current_color.valid())
        return Err(UiError::InvalidValue);
    const auto &viewport = picture.data_->viewport;
    if (target.width == 0 || target.height == 0 || (viewport.width && *viewport.width == 0) ||
        (viewport.height && *viewport.height == 0) ||
        (viewport.view_box && (viewport.view_box->width == 0 || viewport.view_box->height == 0)))
        return Ok(empty{});
    const auto mapping = transform(viewport.mapping({target.x, target.y, target.width, target.height}));
    if (!mapping.valid())
        return Err(UiError::InvalidValue);

    canvas.save();
    canvas.clip(Shape::rectangle(target));
    canvas.transform(mapping);
    for (const auto &shape : picture.data_->shapes) {
        canvas.save();
        canvas.transform(shape.transform);
        const auto fill = shape.fill.resolve(options.current_color);
        if (shape.fill.kind != vecsvg::PaintKind::None && fill.a > 0)
            canvas.fill_path(shape.path, fill, shape.rule);
        const auto stroke = shape.stroke.resolve(options.current_color);
        if (shape.stroke.kind != vecsvg::PaintKind::None && stroke.a > 0 && shape.style.width > 0)
            canvas.stroke_path(shape.path, stroke, shape.style);
        canvas.restore();
    }
    canvas.restore();
    return Ok(empty{});
}
}
