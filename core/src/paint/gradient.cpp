module vui;
import :paint.gradient;

using namespace rstd::prelude;

namespace vui {
auto Gradient::create(GradientKind kind, Point start, Scalar start_radius, Point end, Scalar end_radius,
                      slice<GradientStop> stops, GradientSpread spread, GradientInterpolation interpolation)
    -> Result<Gradient, UiError> {
    if (stops.len() > usize(max_stops))
        return Err(UiError::Limit);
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
    return Ok(Gradient(rstd::sync::Arc<Data>::make(
        Data { kind, start, end, start_radius, end_radius, Vec<GradientStop>::from(stops), spread, interpolation })));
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
