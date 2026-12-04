module vui.render;
import :path;
import :path.tiles;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::gpu::detail {
namespace {
constexpr double max_coordinate = 0x1p22;
constexpr double flatness = 0.125;
constexpr double pi = 3.141592653589793;
constexpr unsigned max_subdivision = 16;
constexpr usize max_path_edges{4096}, max_frame_edges{65536};

auto edge_bounds(slice<PathEdge> edges) -> FrameClipBounds {
    const auto &head = edges[usize()];
    FrameClipBounds bounds{head.start_x, head.start_y, head.start_x, head.start_y};
    auto include = [&](float x, float y) {
        bounds.left = rstd::cmp::min(bounds.left, double(x));
        bounds.top = rstd::cmp::min(bounds.top, double(y));
        bounds.right = rstd::cmp::max(bounds.right, double(x));
        bounds.bottom = rstd::cmp::max(bounds.bottom, double(y));
    };
    for (const auto &edge : edges) {
        include(edge.start_x, edge.start_y);
        include(edge.end_x, edge.end_y);
    }
    return bounds;
}

auto between(Point a, Point b, Scalar t) -> Point { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; }
auto add(Point a, Point b) -> Point { return {a.x + b.x, a.y + b.y}; }
auto subtract(Point a, Point b) -> Point { return {a.x - b.x, a.y - b.y}; }
auto scale(Point point, Scalar amount) -> Point { return {point.x * amount, point.y * amount}; }
auto normal(Point point) -> Point { return {-point.y, point.x}; }
auto cross(Point a, Point b) -> Scalar { return a.x * b.y - a.y * b.x; }
auto dot(Point a, Point b) -> Scalar { return a.x * b.x + a.y * b.y; }
auto distance(Point a, Point b) -> Scalar { return f64(a.x - b.x).hypot(f64(a.y - b.y)).to_primitive(); }

auto direction(Point a, Point b) -> Point {
    const auto delta = subtract(b, a);
    const auto largest = rstd::cmp::max(f64(delta.x).abs(), f64(delta.y).abs()).to_primitive();
    if (largest == 0)
        return {};
    const Point scaled{delta.x / largest, delta.y / largest};
    return scale(scaled, 1 / distance(scaled, {}));
}

auto near(Point a, Point b) -> bool {
    const auto x = a.x - b.x, y = a.y - b.y;
    return x * x + y * y <= flatness * flatness;
}

struct CurveEnds {
    bool start{true}, end{true};
};

struct EdgeList {
    Vec<PathEdge> &edges;
    usize first, limit, cached;
    Option<Error> failure;

    auto fail(ref<str> name, auto actual, auto maximum) -> bool {
        if (!failure)
            failure = Some(Error::limit_exceeded(name, actual, maximum));
        return false;
    }

    auto valid_pixel(Point point) -> bool {
        const auto x = f64(point.x).abs().to_primitive();
        const auto y = f64(point.y).abs().to_primitive();
        if (!(x <= max_coordinate))
            return fail("path_x_pixel_magnitude"_str, x, max_coordinate);
        if (!(y <= max_coordinate))
            return fail("path_y_pixel_magnitude"_str, y, max_coordinate);
        return true;
    }

    auto line(Point a, Point b) -> bool {
        // Horizontal edges never cross a sample ray.
        const auto ay = static_cast<float>(a.y), by = static_cast<float>(b.y);
        if (ay == by)
            return true;
        if (edges.len() == limit) {
            const auto required = edges.len() + usize(1);
            if (limit == max_frame_edges - cached)
                return fail("frame_path_edges"_str, required + cached, max_frame_edges);
            return fail("path_edges_per_path"_str, required - first, max_path_edges);
        }
        edges.push(PathEdge{static_cast<float>(a.x), ay, static_cast<float>(b.x), by});
        return true;
    }

    auto flat_quad(Point a, Point b, Point c, CurveEnds) const -> bool {
        return (a.y == b.y && b.y == c.y) || near(b, between(a, c, .5));
    }
    auto flat_cubic(Point a, Point b, Point c, Point d, CurveEnds) const -> bool {
        return (a.y == b.y && b.y == c.y && c.y == d.y) ||
               (near(b, between(a, d, 1.0 / 3)) && near(c, between(a, d, 2.0 / 3)));
    }
};

template <class Sink> struct Curves {
    Sink &sink;
    EdgeList &edges;
    static constexpr unsigned max_visits = 16384;
    unsigned budget{max_visits};

    auto quad(Point a, Point b, Point c, CurveEnds ends = {}, unsigned depth = 0) -> bool {
        if (!budget)
            return edges.fail("path_curve_visits"_str, max_visits + 1, max_visits);
        --budget;
        if (sink.flat_quad(a, b, c, ends))
            return sink.line(a, c);
        if (depth == max_subdivision) {
            if (!sink.flat_quad(a, b, c, {false, false}))
                return edges.fail("path_subdivision_depth"_str, depth + 1, max_subdivision);
            return sink.line(a, c);
        }
        const auto ab = between(a, b, .5), bc = between(b, c, .5);
        const auto midpoint = between(ab, bc, .5);
        return quad(a, ab, midpoint, {ends.start, false}, depth + 1) &&
               quad(midpoint, bc, c, {false, ends.end}, depth + 1);
    }

    auto cubic(Point a, Point b, Point c, Point d, CurveEnds ends = {}, unsigned depth = 0) -> bool {
        if (!budget)
            return edges.fail("path_curve_visits"_str, max_visits + 1, max_visits);
        --budget;
        if (sink.flat_cubic(a, b, c, d, ends))
            return sink.line(a, d);
        if (depth == max_subdivision) {
            if (!sink.flat_cubic(a, b, c, d, {false, false}))
                return edges.fail("path_subdivision_depth"_str, depth + 1, max_subdivision);
            return sink.line(a, d);
        }
        const auto ab = between(a, b, .5), bc = between(b, c, .5), cd = between(c, d, .5);
        const auto left = between(ab, bc, .5), right = between(bc, cd, .5);
        const auto midpoint = between(left, right, .5);
        return cubic(a, ab, left, midpoint, {ends.start, false}, depth + 1) &&
               cubic(midpoint, right, cd, d, {false, ends.end}, depth + 1);
    }
};

auto append_fill(EdgeList &list, const Path &path, Transform to_pixels) -> bool {
    Curves curves{list, list};
    Point cursor{}, start{};
    for (const auto &command : path.commands()) {
        const auto end = command.verb == PathVerb::Close ? start : to_pixels.map(command.end);
        if (!list.valid_pixel(end))
            return false;
        switch (command.verb) {
        case PathVerb::Move:
            if (!list.line(cursor, start))
                return false;
            start = end;
            break;
        case PathVerb::Line:
        case PathVerb::Close:
            if (!list.line(cursor, end))
                return false;
            break;
        case PathVerb::Quadratic: {
            const auto control = to_pixels.map(command.control1);
            if (!list.valid_pixel(control) || !curves.quad(cursor, control, end))
                return false;
            break;
        }
        case PathVerb::Cubic: {
            const auto a = to_pixels.map(command.control1), b = to_pixels.map(command.control2);
            if (!list.valid_pixel(a) || !list.valid_pixel(b) || !curves.cubic(cursor, a, b, end))
                return false;
            break;
        }
        }
        cursor = end;
    }
    return list.line(cursor, start);
}

struct Stroker {
    EdgeList &edges;
    Transform to_pixels;
    const PathStroke &style;
    Scalar radius, tolerance, arc_step;
    Option<Point> first_direction, last_direction;
    bool new_segment{true};

    auto near_tangent(Point chord, Point tangent) const -> bool {
        return distance(chord, tangent) <= tolerance / radius;
    }
    auto flat_quad(Point a, Point b, Point c, CurveEnds ends) const -> bool {
        if (a == c)
            return a == b;
        if (distance(b, between(a, c, .5)) > tolerance)
            return false;
        if (!ends.start && !ends.end)
            return true;
        const auto chord = direction(a, c);
        return (!ends.start || a == b || near_tangent(chord, direction(a, b))) &&
               (!ends.end || b == c || near_tangent(chord, direction(b, c)));
    }
    auto flat_cubic(Point a, Point b, Point c, Point d, CurveEnds ends) const -> bool {
        if (a == d)
            return a == b && a == c;
        if (distance(b, between(a, d, 1.0 / 3)) > tolerance || distance(c, between(a, d, 2.0 / 3)) > tolerance)
            return false;
        if (!ends.start && !ends.end)
            return true;
        const auto chord = direction(a, d);
        return (!ends.start || near_tangent(chord, direction(a, a != b   ? b
                                                                : a != c ? c
                                                                         : d))) &&
               (!ends.end || near_tangent(chord, direction(d != c   ? c
                                                           : d != b ? b
                                                                    : a,
                                                           d)));
    }

    template <rstd::size_t N> auto polygon(const Point (&points)[N]) -> bool {
        auto previous = to_pixels.map(points[N - 1]);
        if (!edges.valid_pixel(previous))
            return false;
        for (auto point : points) {
            const auto next = to_pixels.map(point);
            if (!edges.valid_pixel(next) || !edges.line(previous, next))
                return false;
            previous = next;
        }
        return true;
    }

    auto wedge(Point center, Point from, Point to, Scalar angle) -> bool {
        const auto slices = f64(angle / arc_step).ceil().to_primitive();
        if (!finite(slices) || slices > max_path_edges.to_primitive())
            return edges.fail("path_stroke_arc_slices"_str, slices, max_path_edges);
        const auto count = static_cast<unsigned>(slices);
        const auto pivot = to_pixels.map(center);
        auto previous = to_pixels.map(add(center, scale(from, radius)));
        if (!edges.valid_pixel(pivot) || !edges.valid_pixel(previous) || !edges.line(pivot, previous))
            return false;
        const auto side = normal(from);
        for (unsigned i = 1; i < count; ++i) {
            const f64 theta(angle * i / count);
            const auto radial = add(scale(from, theta.cos().to_primitive()), scale(side, theta.sin().to_primitive()));
            const auto next = to_pixels.map(add(center, scale(radial, radius)));
            if (!edges.valid_pixel(next) || !edges.line(previous, next))
                return false;
            previous = next;
        }
        const auto end = to_pixels.map(add(center, scale(to, radius)));
        return edges.valid_pixel(end) && edges.line(previous, end) && edges.line(end, pivot);
    }

    auto join(Point center, Point incoming, Point outgoing, StrokeJoin type) -> bool {
        const auto turn = cross(incoming, outgoing);
        const auto cosine = dot(incoming, outgoing);
        if (turn == 0 && cosine > 0)
            return true;
        const auto from = turn >= 0 ? normal(scale(incoming, -1)) : normal(outgoing);
        const auto to = turn >= 0 ? normal(scale(outgoing, -1)) : normal(incoming);
        if (type == StrokeJoin::Round)
            return wedge(center, from, to, f64(turn).abs().atan2(f64(cosine)).to_primitive());
        const auto a = add(center, scale(from, radius)), b = add(center, scale(to, radius));
        // This equivalent bisector formula stays stable when the directions almost reverse.
        const auto midpoint = scale(add(from, to), .5);
        const auto half_cosine = distance(midpoint, {});
        if (type == StrokeJoin::Miter && half_cosine * style.miter_limit >= 1) {
            const auto tip = add(center, scale(direction({}, midpoint), radius / half_cosine));
            return polygon({center, a, tip, b});
        }
        return polygon({center, a, b});
    }

    auto line(Point a, Point b) -> bool {
        if (a == b)
            return true;
        const auto tangent = direction(a, b);
        if (last_direction && !join(a, *last_direction, tangent, new_segment ? style.join : StrokeJoin::Round))
            return false;
        new_segment = false;
        if (!first_direction)
            first_direction = Some(Point(tangent));
        last_direction = Some(Point(tangent));
        const auto side = scale(normal(tangent), radius);
        // All pieces use the same winding so overlap is filled only once by the coverage shader.
        return polygon({subtract(a, side), subtract(b, side), add(b, side), add(a, side)});
    }

    auto cap(Point center, Point outward) -> bool {
        if (style.cap == StrokeCap::Butt)
            return true;
        const auto from = normal(scale(outward, -1));
        if (style.cap == StrokeCap::Round)
            return wedge(center, from, scale(from, -1), pi);
        const auto side = scale(from, radius), end = add(center, scale(outward, radius));
        return polygon({add(center, side), add(end, side), subtract(end, side), subtract(center, side)});
    }

    auto finish(Point start, Point end, bool closed, bool drew) -> bool {
        if (!drew)
            return true;
        if (!first_direction)
            return cap(start, {1, 0}) && cap(start, {-1, 0});
        const auto result = closed ? join(start, *last_direction, *first_direction, style.join)
                                   : cap(start, scale(*first_direction, -1)) && cap(end, *last_direction);
        first_direction = None();
        last_direction = None();
        return result;
    }
};

struct StrokeCurve {
    Point start, control1, control2, end;
    bool straight;

    auto start_direction() const -> Point {
        const auto next = straight ? end : (start != control1 ? control1 : (start != control2 ? control2 : end));
        return direction(start, next);
    }
    auto end_direction() const -> Point {
        const auto previous = straight ? start : (end != control2 ? control2 : (end != control1 ? control1 : start));
        return direction(previous, end);
    }
    void split(Scalar t, StrokeCurve &left, StrokeCurve &right) const {
        if (straight) {
            const auto point = between(start, end, t);
            left = {start, {}, {}, point, true};
            right = {point, {}, {}, end, true};
            return;
        }
        const auto ab = between(start, control1, t), bc = between(control1, control2, t);
        const auto cd = between(control2, end, t);
        const auto a = between(ab, bc, t), b = between(bc, cd, t);
        const auto midpoint = between(a, b, t);
        left = {start, ab, a, midpoint, false};
        right = {midpoint, b, cd, end, false};
    }
    auto portion(Scalar begin, Scalar finish) const -> StrokeCurve {
        if (begin == 0 && finish == 1)
            return *this;
        StrokeCurve left, right;
        split(begin, left, right);
        if (finish == 1)
            return right;
        StrokeCurve middle, remainder;
        right.split((finish - begin) / (1 - begin), middle, remainder);
        return middle;
    }
};

struct ArcMeasure {
    EdgeList &edges;
    Scalar tolerance;
    static constexpr unsigned max_visits = 262144;
    unsigned budget{max_visits};

    auto measure(const StrokeCurve &curve, Scalar error, unsigned depth = 0) -> Scalar {
        const auto chord = distance(curve.start, curve.end);
        if (curve.straight)
            return chord;
        if (budget == 0) {
            edges.fail("path_arc_measure_visits"_str, max_visits + 1, max_visits);
            return f64::NAN_.to_primitive();
        }
        --budget;
        const auto polygon = distance(curve.start, curve.control1) + distance(curve.control1, curve.control2) +
                             distance(curve.control2, curve.end);
        if (!finite(polygon) || polygon - chord <= error || depth == max_subdivision)
            return (polygon + chord) / 2;
        StrokeCurve left, right;
        curve.split(.5, left, right);
        return measure(left, error / 2, depth + 1) + measure(right, error / 2, depth + 1);
    }
    auto parameter(const StrokeCurve &curve, Scalar position, Scalar length) -> Scalar {
        if (position <= 0)
            return 0;
        if (position >= length)
            return 1;
        if (curve.straight)
            return position / length;
        const auto error = rstd::cmp::min(tolerance, length * 1e-6);
        Scalar low{}, high{1};
        for (unsigned i = 0; i < 28; ++i) {
            const auto t = (low + high) / 2;
            StrokeCurve left, right;
            curve.split(t, left, right);
            const auto arc = measure(left, error);
            if (!finite(arc))
                return arc;
            if (f64(arc - position).abs().to_primitive() <= error)
                return t;
            if (arc < position)
                low = t;
            else
                high = t;
        }
        return (low + high) / 2;
    }
};

struct MeasuredSegment {
    StrokeCurve curve;
    Scalar position{}, length{};
};
struct MeasuredSubpath {
    usize first, count;
    Scalar length;
    Point start;
    bool closed;
};

struct MeasuredPath {
    Vec<MeasuredSegment> segments;
    Vec<MeasuredSubpath> subpaths;
    Scalar length{};

    auto load(const Path &path, Transform to_stroke, ArcMeasure &measure) -> bool {
        Point start{}, cursor{};
        usize first{};
        Scalar position{};
        bool began{};
        auto finish = [&](bool closed) {
            const auto count = segments.len() - first;
            if (count != usize())
                subpaths.push({first, count, position, start, closed});
            length += position;
            first = segments.len();
            position = 0;
        };
        for (const auto &command : path.commands()) {
            const auto end = command.verb == PathVerb::Close ? start : to_stroke.map(command.end);
            if (command.verb == PathVerb::Move) {
                finish(false);
                cursor = start = end;
                began = true;
                continue;
            }
            if (command.verb == PathVerb::Close && !began)
                continue;
            StrokeCurve curve{cursor, {}, {}, end, true};
            if (command.verb == PathVerb::Quadratic) {
                const auto control = to_stroke.map(command.control1);
                curve = {cursor, between(cursor, control, 2. / 3), between(end, control, 2. / 3), end, false};
            } else if (command.verb == PathVerb::Cubic) {
                curve = {cursor, to_stroke.map(command.control1), to_stroke.map(command.control2), end, false};
            }
            const auto arc = measure.measure(curve, measure.tolerance);
            if (!finite(arc))
                return measure.edges.fail("path_dash_segment_length"_str, arc, f64::MAX);
            if (!finite(position + arc))
                return measure.edges.fail("path_dash_subpath_length"_str, position + arc, f64::MAX);
            segments.push({curve, position, arc});
            position += arc;
            cursor = end;
            began = command.verb != PathVerb::Close;
            if (!began)
                finish(true);
        }
        finish(false);
        return finite(length) || measure.edges.fail("path_dash_length"_str, length, f64::MAX);
    }
};

// A zero author length makes calibrated distances infinite while leaving viewport distances unchanged.
struct DashDistance {
    Scalar infinite{}, finite_part{};

    auto operator-(DashDistance right) const -> DashDistance {
        return {infinite - right.infinite, finite_part - right.finite_part};
    }
    auto operator<(DashDistance right) const -> bool {
        return infinite < right.infinite || (infinite == right.infinite && finite_part < right.finite_part);
    }
};

struct DashSpan {
    Scalar start, end;
};

struct DashCycle {
    EdgeList &edges;
    Vec<DashDistance> intervals;
    DashDistance phase;
    bool solid{};
    static constexpr unsigned max_intervals = 8192;
    unsigned budget{max_intervals};

    auto load(const StrokeDash &dash, Option<Scalar> path_length, Scalar measured) -> bool {
        const bool zero_author = path_length && *path_length == 0;
        const auto factor = path_length && !zero_author ? measured / *path_length : 1;
        auto convert = [&](StrokeDashValue value) -> DashDistance {
            if (!value.calibrate)
                return {0, value.length};
            return zero_author ? DashDistance{value.length, 0} : DashDistance{0, value.length * factor};
        };
        const auto source = dash.intervals();
        const auto count = source.len().to_primitive();
        const auto entries = count % 2 ? count * 2 : count;
        intervals.reserve(usize(entries));
        DashDistance period{};
        for (rstd::size_t i{}; i < entries; ++i) {
            const auto value = convert(source[usize(i % count)]);
            intervals.push(DashDistance(value));
            period.infinite += value.infinite;
            period.finite_part += value.finite_part;
        }
        phase = convert(dash.offset());
        if (!finite(period.finite_part))
            return edges.fail("path_dash_period"_str, period.finite_part, f64::MAX);
        if (!finite(phase.finite_part))
            return edges.fail("path_dash_phase_magnitude"_str, f64(phase.finite_part).abs(), f64::MAX);
        solid = period.infinite == 0 && period.finite_part == 0;
        if (solid)
            return true;
        if (period.infinite != 0) {
            if (period.finite_part != 0)
                phase.finite_part -= f64(phase.infinite / period.infinite).trunc().to_primitive() * period.finite_part;
            phase.infinite = (f64(phase.infinite) % f64(period.infinite)).to_primitive();
            if (phase < DashDistance{}) {
                phase.infinite += period.infinite;
                phase.finite_part += period.finite_part;
            }
        } else {
            phase.infinite = 0;
            phase.finite_part = (f64(phase.finite_part) % f64(period.finite_part)).to_primitive();
            if (phase.finite_part < 0)
                phase.finite_part += period.finite_part;
        }
        return finite(phase.finite_part) ||
               edges.fail("path_dash_phase_magnitude"_str, f64(phase.finite_part).abs(), f64::MAX);
    }

    auto spans(Vec<DashSpan> &output, Scalar length) -> bool {
        output.clear();
        if (solid) {
            output.push({0, length});
            return true;
        }
        auto offset = phase;
        usize index{};
        const auto count = intervals.len();
        while (index < count && intervals[index] < offset)
            offset = offset - intervals[index++];
        if (index == count)
            index = usize();
        Scalar position{};
        do {
            if (!budget)
                return edges.fail("path_dash_intervals"_str, max_intervals + 1, max_intervals);
            --budget;
            const auto remaining = intervals[index] - offset;
            const auto next = remaining.infinite > 0
                                  ? length
                                  : rstd::cmp::min(length, position + rstd::cmp::max(Scalar(0), remaining.finite_part));
            if (index.to_primitive() % 2 == 0)
                output.push({position, next});
            position = next;
            index = (index + usize(1)) % count;
            offset = {};
        } while (position < length);
        return true;
    }
};

auto segment_at(slice<MeasuredSegment> segments, Scalar position) -> usize {
    usize lo{}, hi = segments.len();
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / usize(2);
        if (segments[mid].position + segments[mid].length <= position)
            lo = mid + usize(1);
        else
            hi = mid;
    }
    return rstd::cmp::min(lo, segments.len() - usize(1));
}

auto draw_dash(Curves<Stroker> &curves, ArcMeasure &measure, slice<MeasuredSegment> segments, DashSpan span,
               Point &start, Point &end) -> bool {
    auto &stroker = curves.sink;
    auto index = segment_at(segments, span.start);
    if (span.start == span.end) {
        if (stroker.style.cap == StrokeCap::Butt)
            return true;
        const auto &part = segments[index];
        const auto t = measure.parameter(part.curve, span.start - part.position, part.length);
        if (!finite(t))
            return measure.edges.fail("path_dash_curve_parameter"_str, t, 1);
        StrokeCurve left, right;
        part.curve.split(t, left, right);
        auto outgoing = right.start_direction(), incoming = left.end_direction();
        while (incoming == Point{} && index != usize())
            incoming = segments[--index].curve.end_direction();
        if (outgoing == Point{})
            outgoing = incoming == Point{} ? Point{1, 0} : incoming;
        if (incoming == Point{})
            incoming = outgoing;
        return stroker.cap(left.end, scale(outgoing, -1)) && stroker.cap(left.end, incoming);
    }
    bool started{};
    for (; index < segments.len(); ++index) {
        const auto &part = segments[index];
        if (part.position >= span.end)
            break;
        if (part.length == 0)
            continue;
        const auto begin = measure.parameter(part.curve, span.start - part.position, part.length);
        const auto finish = measure.parameter(part.curve, span.end - part.position, part.length);
        if (!finite(begin) || !finite(finish))
            return measure.edges.fail("path_dash_curve_parameter"_str, !finite(begin) ? begin : finish, 1);
        const auto curve = part.curve.portion(begin, finish);
        if (!started) {
            start = curve.start;
            started = true;
        }
        end = curve.end;
        stroker.new_segment = true;
        if (curve.straight ? !stroker.line(curve.start, end)
                           : !curves.cubic(curve.start, curve.control1, curve.control2, end))
            return false;
    }
    return true;
}

auto append_dashed(Curves<Stroker> &curves, const Path &path, Transform to_stroke) -> bool {
    auto &stroker = curves.sink;
    ArcMeasure measure{stroker.edges, stroker.tolerance / 8};
    MeasuredPath measured;
    DashCycle cycle{stroker.edges};
    if (!measured.load(path, to_stroke, measure) ||
        !cycle.load(*stroker.style.dashes, stroker.style.path_length, measured.length))
        return false;
    Vec<DashSpan> spans;
    for (const auto &subpath : measured.subpaths) {
        if (!cycle.spans(spans, subpath.length))
            return false;
        if (spans.is_empty())
            continue;
        const auto segments = measured.segments.as_slice().subslice(subpath.first, subpath.count);
        Point start = subpath.start, end = subpath.start;
        usize first{}, last = spans.len();
        const auto head = spans[usize()], tail = spans[last - usize(1)];
        const bool wraps = subpath.closed && head.start == 0 && tail.end == subpath.length && head.start < head.end &&
                           tail.start < tail.end;
        if (wraps && last > usize(1)) {
            Point seam, after;
            if (!draw_dash(curves, measure, segments, tail, start, seam) ||
                !draw_dash(curves, measure, segments, head, after, end) || !stroker.finish(start, end, false, true))
                return false;
            ++first;
            --last;
        }
        for (auto index = first; index < last; ++index) {
            const auto span = spans[index];
            if (!draw_dash(curves, measure, segments, span, start, end))
                return false;
            if (span.start != span.end && !stroker.finish(start, end, wraps && spans.len() == usize(1), true))
                return false;
        }
    }
    return true;
}

auto append_stroke(EdgeList &edges, const Path &path, Transform to_pixels, const PathStroke &style, Scalar raster_x,
                   Scalar raster_y) -> bool {
    Transform to_stroke;
    if (style.non_scaling) {
        to_stroke = {to_pixels.a / raster_x, to_pixels.b / raster_y,  to_pixels.c / raster_x,
                     to_pixels.d / raster_y, to_pixels.tx / raster_x, to_pixels.ty / raster_y};
        to_pixels = {raster_x, 0, 0, raster_y};
    }
    const auto a = f64(to_pixels.a).abs().to_primitive(), b = f64(to_pixels.b).abs().to_primitive();
    const auto c = f64(to_pixels.c).abs().to_primitive(), d = f64(to_pixels.d).abs().to_primitive();
    const auto stretch = f64(rstd::cmp::max(a + b, c + d) * rstd::cmp::max(a + c, b + d)).sqrt().to_primitive();
    const auto radius = style.width / 2;
    if (stretch == 0 || radius == 0)
        return true;
    const auto radius_pixels = radius * stretch;
    if (!finite(radius_pixels))
        return edges.fail("path_stroke_radius_pixels"_str, radius_pixels, f64::MAX);
    const auto arc_step = rstd::cmp::min(pi / 4, f64(8 * flatness / radius_pixels).sqrt().to_primitive());
    Stroker stroker{edges, to_pixels, style, radius, flatness / stretch, arc_step};
    Curves curves{stroker, edges};
    if (style.dashes)
        for (const auto &interval : style.dashes->intervals())
            if (interval.length != 0)
                return append_dashed(curves, path, to_stroke);
    Point cursor{}, start{};
    bool began{}, drew{};
    for (const auto &command : path.commands()) {
        const auto end = to_stroke.map(command.end);
        stroker.new_segment = true;
        bool accepted{};
        switch (command.verb) {
        case PathVerb::Move:
            accepted = stroker.finish(start, cursor, false, drew);
            start = end;
            began = true;
            drew = false;
            break;
        case PathVerb::Line:
            accepted = stroker.line(cursor, end);
            drew = began = true;
            break;
        case PathVerb::Quadratic:
            accepted = curves.quad(cursor, to_stroke.map(command.control1), end);
            drew = began = true;
            break;
        case PathVerb::Cubic:
            accepted = curves.cubic(cursor, to_stroke.map(command.control1), to_stroke.map(command.control2), end);
            drew = began = true;
            break;
        case PathVerb::Close:
            accepted = !began || (stroker.line(cursor, start) && stroker.finish(start, start, true, true));
            cursor = start;
            drew = began = false;
            if (!accepted)
                return false;
            continue;
        }
        if (!accepted)
            return false;
        cursor = end;
    }
    return stroker.finish(start, cursor, false, drew);
}

auto append_path_edges(Vec<PathEdge> &edges, const Path &path, Transform to_pixels, const Option<PathStroke> &stroke,
                       Scalar raster_x = 1, Scalar raster_y = 1, usize cached = {}) -> Result<empty, Error> {
    const auto limit = rstd::cmp::min(edges.len() + max_path_edges, max_frame_edges - cached);
    EdgeList list{edges, edges.len(), limit, cached};
    const bool appended =
        stroke ? append_stroke(list, path, to_pixels, *stroke, raster_x, raster_y) : append_fill(list, path, to_pixels);
    if (!appended)
        return Err(rstd::move(list.failure).unwrap());
    return Ok(empty{});
}
} // namespace

void PathCache::clear() {
    entries_.clear();
    bytes_ = {};
    tile_words_ = {};
    frame_cached_edges_ = {};
}

void PathCache::begin_frame(const SurfaceInfo &surface, PixelSize extent, float raster_x, float raster_y) {
    const Raster raster{extent, surface.generation, surface.scale, raster_x, raster_y};
    if (raster_ != raster) {
        clear();
        raster_ = raster;
        return;
    }
    frame_cached_edges_ = {};
    entries_.retain([&](const PathCommand *, Entry &entry) {
        if (entry.used) {
            entry.used = false;
            return true;
        }
        bytes_ -= entry.bytes;
        tile_words_ -= entry.tile_words();
        return false;
    });
}

auto PathCache::append(Vec<PathEdge> &edges, Vec<PathEdge> &words, const Path &path, Transform to_pixels,
                       const Option<PathStroke> &stroke, bool even_odd, usize max_words)
    -> Result<PreparedPath, Error> {
    constexpr usize max_entries{128}, max_bytes{2 * 1024 * 1024};
    constexpr usize max_cached_words{8 * 1024 * 1024 / sizeof(PathEdge)};
    auto same_stroke = [](const Option<PathStroke> &a, const Option<PathStroke> &b) {
        if (!a || !b)
            return a.is_some() == b.is_some();
        const auto dash_id = [](const Option<StrokeDash> &dash) {
            return dash ? dash->intervals().as_raw_ptr() : nullptr;
        };
        return a->width == b->width && a->cap == b->cap && a->join == b->join && a->miter_limit == b->miter_limit &&
               a->path_length == b->path_length && a->non_scaling == b->non_scaling &&
               dash_id(a->dashes) == dash_id(b->dashes);
    };

    const auto commands = path.commands();
    // The retained Path and StrokeDash own the immutable arrays used for identity.
    const auto key = commands.as_raw_ptr();
    auto entry = commands.is_empty() ? None<mut_ref<Entry>>() : entries_.get_mut(key);
    if (entry && ((*entry)->to_pixels != to_pixels || !same_stroke((*entry)->stroke, stroke)))
        entry = None();
    const auto first = edges.len();
    PreparedPath prepared;
    if (entry && (*entry)->prepared) {
        prepared.geometry = *(*entry)->prepared;
        const auto required = first + frame_cached_edges_ + prepared.geometry.count;
        if (required > max_frame_edges)
            return Err(Error::limit_exceeded("frame_path_edges"_str, required, max_frame_edges));
        frame_cached_edges_ += prepared.geometry.count;
        (*entry)->used = true;
        prepared.edges_reused = true;
    } else {
        auto built = append_path_edges(edges, path, to_pixels, stroke, raster_.x, raster_.y, frame_cached_edges_);
        if (built.is_err())
            return Err(built.unwrap_err());
        prepared.geometry.count = edges.len() - first;
        const auto segments = edges.as_slice().subslice(first, prepared.geometry.count);
        if (!segments.is_empty())
            prepared.geometry.bounds = edge_bounds(segments);
        if (entry) {
            (*entry)->used = true;
            const auto bytes = prepared.geometry.count * usize(sizeof(PathEdge));
            if (bytes <= max_bytes - bytes_) {
                (*entry)->edges = Vec<PathEdge>::from(segments);
                (*entry)->prepared = Some(PathGeometry(prepared.geometry));
                (*entry)->bytes += bytes;
                bytes_ += bytes;
            }
        } else if (!commands.is_empty()) {
            const auto previous = entries_.remove(key);
            if (previous) {
                bytes_ -= previous->bytes;
                tile_words_ -= previous->tile_words();
            }
            const auto dash_bytes =
                stroke && stroke->dashes ? stroke->dashes->intervals().len() * usize(sizeof(StrokeDashValue)) : usize();
            const auto bytes = usize(sizeof(Entry)) + commands.len() * usize(sizeof(PathCommand)) + dash_bytes;
            // Do not retain geometry or tile words for one-off paths.
            if (entries_.len() < max_entries && bytes <= max_bytes - bytes_) {
                entries_.insert(key, {Path(path),
                                      stroke ? Some(stroke->clone()) : None<PathStroke>(),
                                      to_pixels,
                                      {},
                                      {},
                                      {},
                                      bytes,
                                      true});
                bytes_ += bytes;
            }
        }
    }
    if (prepared.geometry.count == usize())
        return Ok(prepared);

    auto *program = entry && (*entry)->prepared ? &(*entry)->tiles[even_odd ? 1 : 0] : nullptr;
    const auto base = words.len();
    if (program && !program->is_empty()) {
        const auto required = base + program->len();
        if (required > max_words)
            return Err(Error::limit_exceeded("path_tile_storage_words"_str, required, max_words));
        // Shader offsets inside the program are relative to its base in this frame.
        words.extend_from_slice(program->as_slice());
        prepared.tile = Index(base.to_primitive());
        prepared.tiles_reused = true;
        return Ok(prepared);
    }

    const auto segments =
        prepared.edges_reused ? (*entry)->edges.as_slice() : edges.as_slice().subslice(first, prepared.geometry.count);
    auto tile = append_path_tiles(words, segments, prepared.geometry.bounds, raster_.extent, even_odd, max_words);
    if (tile.is_err())
        return Err(tile.unwrap_err());
    prepared.tile = tile.unwrap();
    const auto count = words.len() - base;
    if (program && count <= max_cached_words - tile_words_) {
        *program = Vec<PathEdge>::from(words.as_slice().subslice(base, count));
        tile_words_ += count;
    }
    return Ok(prepared);
}

auto append_path_clip(Vec<PathEdge> &edges, Vec<PathEdge> &words, const PathClip &clip, Transform to_world,
                      float scale_x, float scale_y, PixelSize extent, usize max_words)
    -> Result<PathClipProgram, Error> {
    static_assert(PathClip::max_depth <= 16);
    static_assert(static_cast<unsigned>(PathClipKind::Empty) == 0 && static_cast<unsigned>(PathClipKind::Path) == 1 &&
                  static_cast<unsigned>(PathClipKind::Union) == 2 &&
                  static_cast<unsigned>(PathClipKind::Intersect) == 3);

    // Postfix operators refer to the tile programs of the leaves.
    PathEdge ops[PathClip::max_nodes];
    Index count{};
    Option<FrameClipBounds> bounds;
    auto encode = [&](auto &&self, const PathClip &node) -> Result<empty, Error> {
        PathEdge op{static_cast<float>(node.kind()), 0, 0, 0};
        if (node.kind() == PathClipKind::Path) {
            const auto first = edges.len();
            const auto world = to_world * node.transform();
            // Use the same transform precision as a painted path before raster scaling.
            const Transform pixels{Scalar(float(world.a)) * scale_x,  Scalar(float(world.b)) * scale_y,
                                   Scalar(float(world.c)) * scale_x,  Scalar(float(world.d)) * scale_y,
                                   Scalar(float(world.tx)) * scale_x, Scalar(float(world.ty)) * scale_y};
            auto prepared = append_path_edges(edges, node.geometry(), pixels, None());
            if (prepared.is_err())
                return prepared;
            const auto geometry = edges.as_slice().subslice(first, edges.len() - first);
            if (geometry.is_empty()) {
                op.start_x = static_cast<float>(PathClipKind::Empty);
            } else {
                const auto leaf = edge_bounds(geometry);
                const bool even_odd = node.rule() == PathFillRule::EvenOdd;
                auto tile = append_path_tiles(words, geometry, leaf, extent, even_odd, max_words);
                if (tile.is_err())
                    return Err(tile.unwrap_err());
                op.start_y = static_cast<float>(tile.unwrap());
                op.end_y = even_odd ? 1 : 0;
                if (bounds) {
                    bounds->left = rstd::cmp::min(bounds->left, leaf.left);
                    bounds->top = rstd::cmp::min(bounds->top, leaf.top);
                    bounds->right = rstd::cmp::max(bounds->right, leaf.right);
                    bounds->bottom = rstd::cmp::max(bounds->bottom, leaf.bottom);
                } else {
                    bounds = Some(FrameClipBounds(leaf));
                }
            }
        } else if (node.kind() != PathClipKind::Empty) {
            auto left = self(self, node.left());
            if (left.is_err())
                return left;
            auto right = self(self, node.right());
            if (right.is_err())
                return right;
        }
        if (count == PathClip::max_nodes)
            return Err(Error::limit_exceeded("path_clip_nodes"_str, count + 1, PathClip::max_nodes));
        ops[count++] = op;
        return Ok(empty{});
    };
    auto program = encode(encode, clip);
    if (program.is_err())
        return Err(program.unwrap_err());
    if (!bounds)
        return Ok(PathClipProgram{.empty = true});
    const auto first = words.len();
    if (usize(count) > max_words - first)
        return Err(Error::limit_exceeded("path_tile_buffer_words"_str, first + usize(count), max_words));
    for (Index index{}; index < count; ++index)
        words.push(PathEdge(ops[index]));
    return Ok(PathClipProgram{static_cast<Index>(first.to_primitive()), count, *bounds});
}
} // namespace vui::gpu::detail
