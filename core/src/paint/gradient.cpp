module vui;
import :paint.gradient;
import :memory;
import licolor;

using namespace rstd::prelude;

namespace vui {
auto GradientStop::channels(GradientInterpolation interpolation) const -> GradientChannels {
    const auto straight = licolor::unpremultiply(licolor::Premultiplied<licolor::SrgbPrimaries> {
                                                     { f64(color.r), f64(color.g), f64(color.b) },
                                                     f64(color.a) })
                              .color;
    const auto alpha = color.a * opacity;
    if (interpolation == GradientInterpolation::Srgb) {
        const auto [r, g, b] = licolor::to_encoded(straight);
        return { float(r.to_primitive()), float(g.to_primitive()), float(b.to_primitive()), alpha };
    }
    return { float(straight.r.to_primitive()), float(straight.g.to_primitive()), float(straight.b.to_primitive()), alpha };
}

auto Gradient::mapping(Transform to_target) const -> Option<GradientMapping> {
    const auto inverse = to_target.inverse();
    if (!inverse)
        return None();
    const auto origin = start();
    const auto dx = end().x - origin.x, dy = end().y - origin.y;
    const auto r0 = start_radius(), r1 = end_radius();
    const auto magnitude = rstd::cmp::max(rstd::cmp::max(f64(dx).abs().to_primitive(), f64(dy).abs().to_primitive()),
                                          rstd::cmp::max(r0, r1));
    const auto scale = magnitude == 0 ? 1. : magnitude;
    const auto x = dx / scale, y = dy / scale, radius0 = r0 / scale, radius1 = r1 / scale;
    const auto distance_squared = x * x + y * y;
    const auto radius_squared = radius1 * radius1;
    const auto tangent_periodic = kind() == GradientKind::Radial && r0 == 0 && r1 > 0 &&
                                  spread() == GradientSpread::Repeat &&
                                  f64(distance_squared - radius_squared).abs().to_primitive() <= 1e-12 * radius_squared;
    return Some(GradientMapping {
        { inverse->a / scale, inverse->b / scale, inverse->c / scale, inverse->d / scale, (inverse->tx - origin.x) / scale, (inverse->ty - origin.y) / scale },
        { x, y },
        radius0,
        radius1,
        tangent_periodic });
}

auto Gradient::create(GradientKind kind, Point start, Scalar start_radius, Point end, Scalar end_radius,
                      slice<GradientStop> stops, GradientSpread spread, GradientInterpolation interpolation)
    -> Result<Gradient, UiError> {
    if (!finite(start.x) || !finite(start.y) || !finite(end.x) || !finite(end.y) || !finite(start_radius) ||
        !finite(end_radius) || start_radius < 0 || end_radius < 0 || stops.is_empty() ||
        (spread != GradientSpread::Pad && spread != GradientSpread::Repeat && spread != GradientSpread::Reflect) ||
        (interpolation != GradientInterpolation::LinearRgb && interpolation != GradientInterpolation::Srgb))
        return Err(UiError::InvalidValue);
    Scalar previous {};
    for (const auto &stop : stops) {
        if (!finite(stop.offset) || stop.offset < previous || stop.offset > 1 || !stop.color.valid() ||
            !finite(stop.opacity) || stop.opacity < 0 || stop.opacity > 1)
            return Err(UiError::InvalidValue);
        previous = stop.offset;
    }
    auto allocator = memory_allocator(MemoryKind::DisplayList);
    auto values = MemoryVector<GradientStop>::with_capacity_in(stops.len(), allocator.clone());
    values.extend_from_slice(stops);
    return Ok(Gradient(rstd::sync::Arc<Data>::make_in(rstd::move(allocator),
                                                      Data { kind, start, end, start_radius, end_radius, rstd::move(values), spread, interpolation })));
}

auto Gradient::linear(Point start, Point end, slice<GradientStop> stops, GradientSpread spread,
                      GradientInterpolation interpolation) -> Result<Gradient, UiError> {
    return create(GradientKind::Linear, start, 0, end, 0, stops, spread, interpolation);
}

auto Gradient::radial(Point start, Scalar start_radius, Point end, Scalar end_radius, slice<GradientStop> stops,
                      GradientSpread spread, GradientInterpolation interpolation) -> Result<Gradient, UiError> {
    return create(GradientKind::Radial, start, start_radius, end, end_radius, stops, spread, interpolation);
}
} // namespace vui
