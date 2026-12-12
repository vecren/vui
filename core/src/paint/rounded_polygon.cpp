// Adapted from AndroidX Graphics Shapes, Copyright The Android Open Source Project.
// SPDX-License-Identifier: Apache-2.0
module;
#include <rstd/macro.hpp>

module vui;
import rstd;
import :paint.rounded_polygon;

using namespace rstd::prelude;
using rstd::cmp::max;
using rstd::cmp::min;

namespace vui {
namespace {
using namespace detail;

constexpr Index max_vertices = (Path::max_commands - 3) / 4;
constexpr Scalar distance_epsilon = 1e-4;

auto operator+(Point a, Point b) -> Point { return { a.x + b.x, a.y + b.y }; }
auto operator-(Point a, Point b) -> Point { return { a.x - b.x, a.y - b.y }; }
auto operator*(Point point, Scalar scale) -> Point { return { point.x * scale, point.y * scale }; }
auto operator/(Point point, Scalar scale) -> Point { return { point.x / scale, point.y / scale }; }

auto dot(Point a, Point b) -> Scalar { return a.x * b.x + a.y * b.y; }
auto cross(Point a, Point b) -> Scalar { return a.x * b.y - a.y * b.x; }
auto perpendicular(Point point) -> Point { return { -point.y, point.x }; }
auto mix(Point a, Point b, Scalar position) -> Point {
    if (position == 1)
        return b;
    return a + (b - a) * position;
}

auto valid_point(Point point) -> bool { return finite(point.x) && finite(point.y); }
auto valid_rounding(CornerRounding rounding) -> bool {
    return finite(rounding.radius) && rounding.radius >= 0 && finite(rounding.smoothing) &&
           rounding.smoothing >= 0 && rounding.smoothing <= 1;
}

auto length(Point point) -> Scalar {
    const auto scale = max(rstd::f64(point.x).abs().to_primitive(), rstd::f64(point.y).abs().to_primitive());
    if (scale == 0)
        return 0;
    const auto scaled = point / scale;
    return scale * rstd::f64(dot(scaled, scaled)).sqrt().to_primitive();
}

auto direction(Point vector) -> Point {
    const auto distance = length(vector);
    return distance > 0 ? vector / distance : Point {};
}

auto line(Point from, Point to) -> PolygonCubic {
    if (from == to)
        return { from, from, from, from };
    return { from, mix(from, to, 1.0 / 3), mix(from, to, 2.0 / 3), to };
}

auto reversed(PolygonCubic cubic) -> PolygonCubic {
    return { cubic.end, cubic.control2, cubic.control1, cubic.start };
}

auto arc(Point center, Point from, Point to, Scalar radius) -> PolygonCubic {
    const auto first = direction(from - center), last = direction(to - center);
    const auto cosine = max(Scalar(-1), min(Scalar(1), dot(first, last)));
    if (cosine > .999)
        return line(from, to);
    const auto sine_half = rstd::f64((1 - cosine) / 2).sqrt().to_primitive();
    const auto cosine_half = rstd::f64((1 + cosine) / 2).sqrt().to_primitive();
    const auto tangent = (4.0 / 3) * (sine_half / (1 + cosine_half)) * radius;
    const auto length = cross(first, last) < 0 ? -tangent : tangent;
    return { from, from + perpendicular(first) * length, to - perpendicular(last) * length, to };
}

struct Bounds {
    Point lower, upper;

    void include(Point point) {
        lower = { min(lower.x, point.x), min(lower.y, point.y) };
        upper = { max(upper.x, point.x), max(upper.y, point.y) };
    }
    auto rect() const -> Rect { return { lower.x, lower.y, upper.x - lower.x, upper.y - lower.y }; }
};

struct CutRatios {
    Scalar rounding { 1 }, smoothing { 1 };
};

struct Corner {
    Point vertex, incoming, outgoing;
    CornerRounding rounding;
    Scalar round_cut {};

    Corner(Point previous, Point current, Point next, CornerRounding rounding)
        : vertex(current), incoming(direction(previous - current)), outgoing(direction(next - current)),
          rounding(rounding) {
        const auto sine = rstd::f64(cross(incoming, outgoing)).abs().to_primitive();
        if (sine > 1e-3)
            round_cut = rounding.radius * ((1 + dot(incoming, outgoing)) / sine);
    }

    auto smoothing_cut() const -> Scalar { return round_cut * rounding.smoothing; }
    auto allowed_cut(CutRatios ratio) const -> Scalar {
        return round_cut * ratio.rounding + smoothing_cut() * ratio.smoothing;
    }
    auto actual_smoothing(Scalar allowed) const -> Scalar {
        if (rounding.smoothing == 0 || allowed <= round_cut)
            return 0;
        return min(rounding.smoothing, (allowed - round_cut) / round_cut);
    }
};

auto cut_ratios(const Corner &a, const Corner &b) -> CutRatios {
    const auto available = length(b.vertex - a.vertex);
    const auto rounding = a.round_cut + b.round_cut;
    if (rounding > available)
        return { available / rounding, 0 };
    const auto smoothing = a.smoothing_cut() + b.smoothing_cut();
    if (rounding + smoothing > available)
        return { 1, (available - rounding) / smoothing };
    return {};
}

auto flank(Point vertex, Point side, Point intersection, Point other_intersection, Point center,
           Scalar radius, Scalar cut, Scalar smoothing) -> PolygonCubic {
    if (smoothing == 0)
        return line(intersection, intersection);
    const auto start = vertex + side * (cut * (1 + smoothing));
    const auto target = mix(intersection, other_intersection, smoothing / 2);
    const auto radial = direction(target - center);
    const auto end = center + radial * radius;
    const auto divisor = dot(side, radial);
    const auto distance = dot(end - vertex, radial);
    auto control = intersection;
    if (rstd::f64(divisor).abs().to_primitive() >= distance_epsilon &&
        rstd::f64(divisor).abs().to_primitive() >= distance_epsilon * rstd::f64(distance).abs().to_primitive())
        control = vertex + side * (distance / divisor);
    return { start, mix(start, control, 2.0 / 3), control, end };
}

struct CornerCurves {
    PolygonCubic entering, middle, leaving;
    bool rounded {};

    auto start() const -> Point { return rounded ? entering.start : middle.start; }
    auto end() const -> Point { return rounded ? leaving.end : middle.end; }
};

auto rounded_corner(const Corner &corner, Scalar incoming_cut, Scalar outgoing_cut, Scalar epsilon) -> CornerCurves {
    const auto allowed = min(incoming_cut, outgoing_cut);
    const auto vertex = corner.vertex;
    if (corner.round_cut <= epsilon || allowed <= epsilon || corner.rounding.radius <= epsilon)
        return { {}, line(vertex, vertex), {}, false };

    const auto cut = min(allowed, corner.round_cut);
    const auto radius = corner.rounding.radius * (cut / corner.round_cut);
    const auto center = vertex + direction(corner.incoming + corner.outgoing) * length({ radius, cut });
    const auto first = vertex + corner.incoming * cut;
    const auto last = vertex + corner.outgoing * cut;
    const auto entering = flank(vertex, corner.incoming, first, last, center, radius, cut, corner.actual_smoothing(incoming_cut));
    const auto leaving = reversed(flank(vertex, corner.outgoing, last, first, center, radius, cut, corner.actual_smoothing(outgoing_cut)));
    return { entering, arc(center, entering.end, leaving.start, radius), leaving, true };
}

template <class Visit>
void visit_path_cubics(const RoundedPolygonData &data, Visit visit) {
    auto emit = [&visit](const PolygonCubic &cubic) {
        if (cubic.start != cubic.end || cubic.start != cubic.control1 || cubic.start != cubic.control2)
            visit(cubic);
    };
    if (data.features[usize {}].count != 3) {
        for (const auto &cubic : data.cubics)
            emit(cubic);
        return;
    }

    // AndroidX starts the outline in the middle of the first rounded corner.
    PolygonCubic before, after;
    data.cubics[usize(1)].split(.5, before, after);
    emit(after);
    for (usize i(2); i < data.cubics.len(); ++i)
        emit(data.cubics[i]);
    emit(data.cubics[usize {}]);
    emit(before);
}

auto outline_bounds(const RoundedPolygonData &data) -> Result<Rect, PolygonError> {
    Option<Bounds> bounds;
    bool valid = valid_point(data.center);
    visit_path_cubics(data, [&](const PolygonCubic &cubic) {
        if (!bounds)
            bounds = Some(Bounds { cubic.start, cubic.start });
        for (auto point : { cubic.start, cubic.control1, cubic.control2, cubic.end }) {
            valid = valid && valid_point(point);
            bounds->include(point);
        }
    });
    if (!valid)
        return Err(PolygonError::InvalidValue);
    if (!bounds)
        return Err(PolygonError::InvalidContour);
    const auto rect = bounds->rect();
    if (!rect.valid())
        return Err(PolygonError::InvalidValue);
    if (rect.width == 0 || rect.height == 0)
        return Err(PolygonError::InvalidContour);
    return Ok(rect);
}

template <class Map>
auto map_polygon(const RoundedPolygonData &source, Map map, bool reflected = false)
    -> Result<RoundedPolygonData, PolygonError> {
    RoundedPolygonData data;
    data.center = map(source.center);
    data.cubics.reserve(source.cubics.len());
    data.features.reserve(source.features.len());
    for (usize i {}; i < source.features.len(); ++i) {
        // Keep the first corner first when reversing the traversal.
        const auto index = reflected && i != usize {} ? source.features.len() - i : i;
        const auto &feature = source.features[index];
        data.features.push(PolygonFeature { static_cast<Index>(data.cubics.len().to_primitive()), feature.count, feature.corner, feature.convex });
        for (Index j {}; j < feature.count; ++j) {
            auto cubic = source.cubics[usize(feature.first + (reflected ? feature.count - 1 - j : j))];
            if (reflected)
                cubic = reversed(cubic);
            data.cubics.push(PolygonCubic { map(cubic.start), map(cubic.control1), map(cubic.control2), map(cubic.end) });
        }
    }
    data.bounds = rstd_try(outline_bounds(data));
    return Ok(rstd::move(data));
}
}

auto detail::PolygonCubic::point(Scalar progress) const -> Point {
    const auto a = mix(start, control1, progress);
    const auto b = mix(control1, control2, progress);
    const auto c = mix(control2, end, progress);
    return mix(mix(a, b, progress), mix(b, c, progress), progress);
}

void detail::PolygonCubic::split(Scalar progress, PolygonCubic &before, PolygonCubic &after) const {
    const auto a = mix(start, control1, progress);
    const auto b = mix(control1, control2, progress);
    const auto c = mix(control2, end, progress);
    const auto d = mix(a, b, progress);
    const auto e = mix(b, c, progress);
    const auto midpoint = mix(d, e, progress);
    after = { midpoint, e, c, end };
    before = { start, a, d, midpoint };
}

auto RoundedPolygon::create(slice<Point> vertices, CornerRounding rounding, slice<CornerRounding> per_vertex,
                            Option<Point> center) -> Result<RoundedPolygon, PolygonError> {
    if (vertices.len() > usize(max_vertices))
        return Err(PolygonError::Limit);
    if (vertices.len() < usize(3))
        return Err(PolygonError::InvalidContour);
    if (!valid_rounding(rounding) || (!per_vertex.is_empty() && per_vertex.len() != vertices.len()) ||
        (center && !valid_point(*center)))
        return Err(PolygonError::InvalidValue);

    Bounds vertex_bounds { vertices[usize {}], vertices[usize {}] };
    for (auto vertex : vertices) {
        if (!valid_point(vertex))
            return Err(PolygonError::InvalidValue);
        vertex_bounds.include(vertex);
    }
    const auto bounds = vertex_bounds.rect();
    if (!bounds.valid())
        return Err(PolygonError::InvalidValue);
    if (bounds.width == 0 || bounds.height == 0)
        return Err(PolygonError::InvalidContour);

    const auto count = static_cast<Index>(vertices.len().to_primitive());
    const auto span = max(bounds.width, bounds.height);
    const auto origin = vertex_bounds.lower;
    auto relative_vertex = [&](Index index) {
        return (vertices[usize(index)] - origin) / span;
    };
    Scalar area {};
    Point mean {};
    for (Index i {}; i < count; ++i) {
        const auto vertex = relative_vertex(i);
        area += cross(vertex, relative_vertex((i + 1) % count));
        mean = mean + vertex / count;
    }
    if (area == 0)
        return Err(PolygonError::InvalidContour);
    auto index = [&](Index i) {
        return usize(area < 0 && i != 0 ? count - i : i);
    };

    Vec<Corner> corners;
    corners.reserve(usize(count));
    for (Index i {}; i < count; ++i) {
        const auto selected = per_vertex.is_empty() ? rounding : per_vertex[index(i)];
        if (!valid_rounding(selected))
            return Err(PolygonError::InvalidValue);
        Corner corner { vertices[index((i + count - 1) % count)], vertices[index(i)], vertices[index((i + 1) % count)], selected };
        if (!finite(corner.round_cut) || !finite(corner.round_cut + corner.smoothing_cut()))
            return Err(PolygonError::InvalidValue);
        corners.push(rstd::move(corner));
    }
    Vec<CutRatios> cuts;
    Vec<CornerCurves> curves;
    cuts.reserve(usize(count));
    curves.reserve(usize(count));
    for (Index i {}; i < count; ++i)
        cuts.push(cut_ratios(corners[usize(i)], corners[usize((i + 1) % count)]));
    const auto epsilon = min(span, Scalar(1)) * distance_epsilon;
    for (Index i {}; i < count; ++i) {
        const auto &corner = corners[usize(i)];
        curves.push(rounded_corner(corner, corner.allowed_cut(cuts[usize((i + count - 1) % count)]), corner.allowed_cut(cuts[usize(i)]), epsilon));
    }

    RoundedPolygonData data;
    data.center = center.unwrap_or(origin + mean * span);
    data.cubics.reserve(usize(4 * count));
    data.features.reserve(usize(2 * count));
    for (Index i {}; i < count; ++i) {
        const auto &corner = corners[usize(i)];
        const auto &prepared = curves[usize(i)];
        const auto first = static_cast<Index>(data.cubics.len().to_primitive());
        data.features.push(PolygonFeature { first, prepared.rounded ? 3u : 1u, true, cross(corner.outgoing, corner.incoming) > 0 });
        if (prepared.rounded)
            data.cubics.push(PolygonCubic(prepared.entering));
        data.cubics.push(PolygonCubic(prepared.middle));
        if (prepared.rounded)
            data.cubics.push(PolygonCubic(prepared.leaving));
        data.features.push(PolygonFeature { static_cast<Index>(data.cubics.len().to_primitive()), 1, false, false });
        data.cubics.push(line(prepared.end(), curves[usize((i + 1) % count)].start()));
    }
    data.bounds = rstd_try(outline_bounds(data));
    return Ok(RoundedPolygon(rstd::sync::Arc<RoundedPolygonData>::make(rstd::move(data))));
}

auto RoundedPolygon::transformed(Transform transform) const -> Result<RoundedPolygon, PolygonError> {
    if (!transform.valid())
        return Err(PolygonError::InvalidValue);
    const auto x_scale = max(rstd::f64(transform.a).abs().to_primitive(), rstd::f64(transform.b).abs().to_primitive());
    const auto y_scale = max(rstd::f64(transform.c).abs().to_primitive(), rstd::f64(transform.d).abs().to_primitive());
    if (x_scale == 0 || y_scale == 0)
        return Err(PolygonError::InvalidContour);
    const auto determinant = (transform.a / x_scale) * (transform.d / y_scale) -
                             (transform.b / x_scale) * (transform.c / y_scale);
    if (determinant == 0)
        return Err(PolygonError::InvalidContour);
    auto data = rstd_try(map_polygon(*data_, [transform](Point point) {
        return transform.map(point);
    },
                                     determinant < 0));
    return Ok(RoundedPolygon(rstd::sync::Arc<RoundedPolygonData>::make(rstd::move(data))));
}

auto RoundedPolygon::normalized() const -> Result<RoundedPolygon, PolygonError> {
    const auto box = bounds();
    const auto side = max(box.width, box.height);
    const Point origin { box.x, box.y };
    const Point inset { (side - box.width) / side / 2, (side - box.height) / side / 2 };
    auto data = rstd_try(map_polygon(*data_, [=](Point point) {
        return (point - origin) / side + inset;
    }));
    return Ok(RoundedPolygon(rstd::sync::Arc<RoundedPolygonData>::make(rstd::move(data))));
}

auto RoundedPolygon::radially_normalized() const -> Result<RoundedPolygon, PolygonError> {
    const auto origin = center();
    Scalar radius {};
    bool valid = true;
    visit_path_cubics(*data_, [&](const detail::PolygonCubic &cubic) {
        for (const auto point : { cubic.start, cubic.point(.5) }) {
            const auto offset = point - origin;
            if (!valid_point(offset)) {
                valid = false;
                continue;
            }
            radius = max(radius, length(offset));
        }
    });
    if (!valid || !finite(radius))
        return Err(PolygonError::InvalidValue);
    if (radius <= 0)
        return Err(PolygonError::InvalidContour);
    auto data = rstd_try(map_polygon(*data_, [=](Point point) {
        return (point - origin) / radius * .5 + Point { .5, .5 };
    }));
    return Ok(RoundedPolygon(rstd::sync::Arc<RoundedPolygonData>::make(rstd::move(data))));
}

auto RoundedPolygon::rotation_radius() const -> Scalar {
    Scalar radius {};
    for (const auto &cubic : data_->cubics) {
        detail::PolygonCubic before, after;
        cubic.split(.5, before, after);
        for (auto point : { before.start, before.control1, before.control2, before.end, after.control1, after.control2, after.end })
            radius = max(radius, length(point - center()));
    }
    return radius;
}

auto RoundedPolygon::path() const -> Result<Path, PathError> {
    Vec<PathCommand> commands;
    commands.reserve(data_->cubics.len() + usize(3));
    visit_path_cubics(*data_, [&](const detail::PolygonCubic &cubic) {
        if (commands.is_empty())
            commands.push(PathCommand { PathVerb::Move, cubic.start });
        commands.push(PathCommand { PathVerb::Cubic, cubic.end, cubic.control1, cubic.control2 });
    });
    commands.push(PathCommand { PathVerb::Close });
    return Path::create(commands.as_slice());
}
}
