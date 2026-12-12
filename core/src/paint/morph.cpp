// Adapted from AndroidX Graphics Shapes, Copyright The Android Open Source Project.
// SPDX-License-Identifier: Apache-2.0
module vui;
import :paint.morph;
import :paint.path;
import :paint.rounded_polygon;
import :types;
import rstd;

using namespace rstd::prelude;
using rstd::cmp::max;
using rstd::cmp::min;

namespace vui {
namespace {
using detail::PolygonCubic;
using detail::RoundedPolygonData;

constexpr Scalar feature_epsilon = 1e-4;
constexpr Scalar alignment_epsilon = 1e-6;
constexpr usize max_feature_pairs { 1u << 20 };
constexpr unsigned chord_count = 3;

struct MeasuredCurve {
    PolygonCubic cubic;
    Scalar begin {}, end {};
};

struct MeasuredCorner {
    Point center;
    Scalar progress {};
    bool convex {};
};

struct MeasuredOutline {
    Vec<MeasuredCurve> curves;
    Vec<MeasuredCorner> corners;
    Scalar scale {};
};

auto wrap(Scalar value) -> Scalar {
    const auto fraction = value - rstd::f64(value).floor().to_primitive();
    return fraction < 1 ? fraction : 0;
}

auto circular_distance(Scalar from, Scalar to) -> Scalar {
    const auto difference = rstd::f64(to - from).abs().to_primitive();
    return min(difference, 1 - difference);
}

auto in_circular_range(Scalar value, Scalar from, Scalar to) -> bool {
    return from <= to ? from <= value && value <= to : from <= value || value <= to;
}

auto scaled_difference(Scalar from, Scalar to, Scalar scale) -> Scalar {
    const auto difference = from - to;
    return finite(difference) ? difference / scale : from / scale - to / scale;
}

auto squared_distance(Point from, Point to, Scalar scale) -> Scalar {
    const auto x = scaled_difference(from.x, to.x, scale);
    const auto y = scaled_difference(from.y, to.y, scale);
    return x * x + y * y;
}

auto chord_lengths(const PolygonCubic &cubic, Scalar scale, Scalar (&lengths)[chord_count]) -> Scalar {
    Point previous = cubic.start;
    Scalar length {};
    for (unsigned i = 0; i < chord_count; ++i) {
        const auto next = i + 1 == chord_count ? cubic.end : cubic.point(Scalar(i + 1) / chord_count);
        lengths[i] = rstd::f64(squared_distance(previous, next, scale)).sqrt().to_primitive();
        length += lengths[i];
        previous = next;
    }
    return length;
}

auto measure(const RoundedPolygonData &polygon) -> Result<MeasuredOutline, PolygonError> {
    MeasuredOutline outline;
    outline.scale = max(polygon.bounds.width, polygon.bounds.height);
    auto perimeter = Vec<Scalar>::with_capacity(polygon.cubics.len() + usize(1));
    perimeter.push(0.);
    Scalar total {};
    for (const auto &cubic : polygon.cubics) {
        Scalar lengths[chord_count];
        total += chord_lengths(cubic, outline.scale, lengths);
        perimeter.push(Scalar(total));
    }
    if (!finite(total) || total <= 0)
        return Err(PolygonError::InvalidContour);

    for (auto &distance : perimeter)
        distance /= total;
    outline.curves.reserve(polygon.cubics.len());
    for (usize i {}; i < polygon.cubics.len(); ++i) {
        const auto next = i + usize(1);
        if (perimeter[next] > perimeter[i])
            outline.curves.push({ polygon.cubics[i], perimeter[i], perimeter[next] });
    }
    for (const auto &feature : polygon.features) {
        if (!feature.corner || feature.count == 0)
            continue;
        const auto start = polygon.cubics[usize(feature.first)].start;
        const auto end = polygon.cubics[usize(feature.first + feature.count - 1)].end;
        const auto middle = usize(feature.first + feature.count / 2);
        const auto progress = wrap((perimeter[middle] + perimeter[middle + usize(1)]) * .5);
        outline.corners.push({ { start.x * .5 + end.x * .5, start.y * .5 + end.y * .5 }, progress, feature.convex });
    }
    return Ok(rstd::move(outline));
}

struct ProgressPair {
    Scalar from, to;
};

struct CornerPair {
    usize from, to;
    Scalar distance;
};

auto corner_map(slice<MeasuredCorner> from, slice<MeasuredCorner> to) -> Result<Vec<ProgressPair>, PolygonError> {
    const auto count = from.len() * to.len();
    if (count > max_feature_pairs)
        return Err(PolygonError::Limit);

    Scalar scale {};
    for (const auto corners : { from, to })
        for (const auto &corner : corners)
            scale = max(scale, max(rstd::f64(corner.center.x).abs().to_primitive(), rstd::f64(corner.center.y).abs().to_primitive()));
    if (scale == 0)
        scale = 1;

    auto candidates = Vec<CornerPair>::with_capacity(count);
    Vec<bool> used_from, used_to;
    for (usize i {}; i < from.len(); ++i) {
        used_from.push(false);
        for (usize j {}; j < to.len(); ++j) {
            if (from[i].convex == to[j].convex)
                candidates.push({ i, j, squared_distance(from[i].center, to[j].center, scale) });
        }
    }
    for (usize j {}; j < to.len(); ++j)
        used_to.push(false);
    rstd::slice_::sort_by(candidates.as_mut_slice().as_mut_ref(), [](const auto &left, const auto &right) {
        if (left.distance < right.distance)
            return strong_ordering::less;
        if (left.distance > right.distance)
            return strong_ordering::greater;
        if (left.from != right.from)
            return left.from <=> right.from;
        return left.to <=> right.to;
    });

    Vec<ProgressPair> knots;
    for (const auto &candidate : candidates) {
        if (used_from[candidate.from] || used_to[candidate.to])
            continue;
        const auto count = knots.len();
        const auto a = from[candidate.from].progress;
        const auto b = to[candidate.to].progress;
        usize position {};
        while (position < count && knots[position].from < a)
            ++position;
        if (count != usize()) {
            const auto previous = knots[(position + count - usize(1)) % count];
            const auto next = knots[position % count];
            if (circular_distance(a, previous.from) <= feature_epsilon ||
                circular_distance(a, next.from) <= feature_epsilon ||
                circular_distance(b, previous.to) <= feature_epsilon ||
                circular_distance(b, next.to) <= feature_epsilon)
                continue;
            if (count > usize(1) && !in_circular_range(b, previous.to, next.to))
                continue;
        }
        knots.insert(position, { a, b });
        used_from[candidate.from] = true;
        used_to[candidate.to] = true;
    }
    if (knots.is_empty())
        knots.push({ 0, 0 });
    if (knots.len() == usize(1)) {
        const auto first = knots[usize()];
        const ProgressPair opposite { wrap(first.from + .5), wrap(first.to + .5) };
        knots.insert(opposite.from < first.from ? usize() : usize(1), ProgressPair(opposite));
    }
    return Ok(rstd::move(knots));
}

auto align_map(Vec<ProgressPair> &knots) -> Scalar {
    const auto first = knots[usize()];
    const auto last = knots[knots.len() - usize(1)];
    const auto tail = 1 - last.from;
    auto progress = wrap(first.to - last.to) * (first.from / (tail + first.from));
    const auto offset = wrap(first.to - progress);
    auto aligned = Vec<ProgressPair>::with_capacity(knots.len() + usize(2));
    aligned.push({ 0, 0 });
    auto previous = first;
    for (const auto knot : knots) {
        progress += wrap(knot.to - previous.to);
        // Roundoff at the seam can collapse a knot onto an endpoint.
        if (progress > 0 && progress < 1)
            aligned.push({ knot.from, progress });
        previous = knot;
    }
    aligned.push({ 1, 1 });
    knots = rstd::move(aligned);
    return offset;
}

auto map_progress(slice<ProgressPair> knots, Scalar progress, bool reverse = false) -> Scalar {
    const auto input = [reverse](ProgressPair pair) {
        return reverse ? pair.to : pair.from;
    };
    const auto output = [reverse](ProgressPair pair) {
        return reverse ? pair.from : pair.to;
    };
    usize upper(1);
    while (input(knots[upper]) < progress)
        ++upper;
    const auto from = knots[upper - usize(1)];
    const auto to = knots[upper];
    const auto t = (progress - input(from)) / (input(to) - input(from));
    return output(from) + (output(to) - output(from)) * t;
}

auto split_curve(MeasuredCurve curve, Scalar position, Scalar scale, MeasuredCurve &after) -> MeasuredCurve {
    const auto cut = max(curve.begin, min(position, curve.end));
    Scalar parameter {};
    if (cut == curve.end) {
        parameter = 1;
    } else if (cut > curve.begin) {
        Scalar lengths[chord_count];
        const auto length = chord_lengths(curve.cubic, scale, lengths);
        auto remaining = length * ((cut - curve.begin) / (curve.end - curve.begin));
        parameter = 1;
        for (unsigned i = 0; i < chord_count; ++i) {
            if (lengths[i] > 0 && remaining <= lengths[i]) {
                parameter = (Scalar(i) + remaining / lengths[i]) / chord_count;
                break;
            }
            remaining -= lengths[i];
        }
    }
    MeasuredCurve before { .begin = curve.begin, .end = cut };
    after = { .begin = cut, .end = curve.end };
    curve.cubic.split(parameter, before.cubic, after.cubic);
    return before;
}

auto align_outline(Vec<MeasuredCurve> curves, Scalar offset, Scalar scale) -> Vec<MeasuredCurve> {
    if (offset == 0)
        return curves;
    usize cut {};
    while (curves[cut].end <= offset)
        ++cut;
    MeasuredCurve after;
    const auto before = split_curve(curves[cut], offset, scale, after);

    auto rotated = Vec<MeasuredCurve>::with_capacity(curves.len() + usize(1));
    auto previous_end = after.end - offset;
    rotated.push({ after.cubic, 0, previous_end });
    for (usize i(1); i < curves.len(); ++i) {
        const auto current = cut + i;
        auto curve = curves[current % curves.len()];
        const auto end = current >= curves.len() ? (1 - offset) + curve.end : curve.end - offset;
        rotated.push({ curve.cubic, previous_end, end });
        previous_end = end;
    }
    if (before.end > before.begin)
        rotated.push({ before.cubic, previous_end, 1 });
    else
        rotated[rotated.len() - usize(1)].end = 1;
    return rotated;
}

auto blend(Point from, Point to, Scalar progress) -> Point {
    auto coordinate = [progress](Scalar a, Scalar b) {
        return a == b ? a : a * (1 - progress) + b * progress;
    };
    return { coordinate(from.x, to.x), coordinate(from.y, to.y) };
}

auto polygon_error(PathError error) -> PolygonError {
    switch (error) {
    case PathError::Limit:
        return PolygonError::Limit;
    case PathError::InvalidValue:
        return PolygonError::InvalidValue;
    case PathError::InvalidCommand:
        return PolygonError::InvalidContour;
    }
    return PolygonError::InvalidContour;
}
}

auto Morph::create(const RoundedPolygon &from, const RoundedPolygon &to) -> Result<Morph, PolygonError> {
    auto from_path = from.path();
    if (from_path.is_err())
        return Err(polygon_error(from_path.unwrap_err()));
    auto to_path = to.path();
    if (to_path.is_err())
        return Err(polygon_error(to_path.unwrap_err()));

    Data data { from_path.unwrap(), to_path.unwrap(), {} };
    if (data.from == data.to)
        return Ok(Morph(rstd::sync::Arc<Data>::make(rstd::move(data))));

    auto source = measure(*from.data_);
    if (source.is_err())
        return Err(source.unwrap_err());
    auto target = measure(*to.data_);
    if (target.is_err())
        return Err(target.unwrap_err());
    auto map = corner_map(source->corners.as_slice(), target->corners.as_slice());
    if (map.is_err())
        return Err(map.unwrap_err());

    const auto offset = align_map(*map);
    const auto knots = map->as_slice();
    const auto &source_curves = source->curves;
    const auto target_curves = align_outline(rstd::move(target->curves), offset, target->scale);
    const auto source_count = source_curves.len();
    const auto target_count = target_curves.len();
    constexpr usize max_curves { Path::max_commands - 2 };
    data.curves.reserve(min(max_curves, source_count + target_count));
    usize i {}, j {};
    auto left = source_curves[i];
    auto right = target_curves[j];
    while (i < source_count && j < target_count) {
        if (data.curves.len() == max_curves)
            return Err(PolygonError::Limit);
        const bool last_left = i + usize(1) == source_count;
        const bool last_right = j + usize(1) == target_count;
        const auto left_end = left.end;
        const auto right_end = last_right ? 1 : map_progress(knots, right.end, true);
        // Both final segments must end together, even if an intermediate end is very close to 1.
        if ((last_left && !last_right) || left_end > right_end + alignment_epsilon) {
            const auto segment = split_curve(left, right_end, source->scale, left);
            data.curves.push({ segment.cubic, right.cubic });
            if (++j < target_count)
                right = target_curves[j];
        } else if ((!last_left && last_right) || right_end > left_end + alignment_epsilon) {
            const auto target_cut = map_progress(knots, left_end);
            const auto segment = split_curve(right, target_cut, target->scale, right);
            data.curves.push({ left.cubic, segment.cubic });
            if (++i < source_count)
                left = source_curves[i];
        } else {
            data.curves.push({ left.cubic, right.cubic });
            if (++i < source_count)
                left = source_curves[i];
            if (++j < target_count)
                right = target_curves[j];
        }
    }
    return Ok(Morph(rstd::sync::Arc<Data>::make(rstd::move(data))));
}

auto Morph::path(Scalar progress) const -> Result<Path, PathError> {
    if (!finite(progress))
        return Err(PathError::InvalidValue);
    if (progress == 0 || data_->curves.is_empty())
        return Ok(Path(data_->from));
    if (progress == 1)
        return Ok(Path(data_->to));

    const auto &first = data_->curves[usize()];
    const auto start = blend(first.from.start, first.to.start, progress);
    auto commands = Vec<PathCommand>::with_capacity(data_->curves.len() + usize(2));
    commands.push({ PathVerb::Move, start });
    for (usize i {}; i < data_->curves.len(); ++i) {
        const auto &curve = data_->curves[i];
        const auto end = i + usize(1) == data_->curves.len() ? start : blend(curve.from.end, curve.to.end, progress);
        commands.push({ PathVerb::Cubic, end, blend(curve.from.control1, curve.to.control1, progress), blend(curve.from.control2, curve.to.control2, progress) });
    }
    commands.push({ PathVerb::Close });
    return Path::create(commands.as_slice());
}
} // namespace vui
