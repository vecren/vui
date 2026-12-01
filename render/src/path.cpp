module vui.render;
import :path;

using namespace rstd::prelude;

namespace vui::gpu::detail {
namespace {
constexpr double max_coordinate = 0x1p22;
constexpr double flatness = 0.125;
constexpr double pi = 3.141592653589793;
constexpr unsigned max_subdivision = 16;
constexpr usize max_path_edges{4096}, max_frame_edges{65536};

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

auto valid_pixel(Point point) -> bool {
    return f64(point.x).abs() <= f64(max_coordinate) && f64(point.y).abs() <= f64(max_coordinate);
}

struct CurveEnds {
    bool start{true}, end{true};
};

struct EdgeList {
    Vec<PathEdge> &edges;
    usize limit;

    auto line(Point a, Point b) -> bool {
        // Horizontal edges never cross a sample ray.
        const auto ay = static_cast<float>(a.y), by = static_cast<float>(b.y);
        if (ay == by)
            return true;
        if (edges.len() == limit)
            return false;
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
    unsigned budget{16384};

    auto quad(Point a, Point b, Point c, CurveEnds ends = {}, unsigned depth = 0) -> bool {
        if (!budget)
            return false;
        --budget;
        if (sink.flat_quad(a, b, c, ends))
            return sink.line(a, c);
        if (depth == max_subdivision)
            return sink.flat_quad(a, b, c, {false, false}) && sink.line(a, c);
        const auto ab = between(a, b, .5), bc = between(b, c, .5);
        const auto midpoint = between(ab, bc, .5);
        return quad(a, ab, midpoint, {ends.start, false}, depth + 1) &&
               quad(midpoint, bc, c, {false, ends.end}, depth + 1);
    }

    auto cubic(Point a, Point b, Point c, Point d, CurveEnds ends = {}, unsigned depth = 0) -> bool {
        if (!budget)
            return false;
        --budget;
        if (sink.flat_cubic(a, b, c, d, ends))
            return sink.line(a, d);
        if (depth == max_subdivision)
            return sink.flat_cubic(a, b, c, d, {false, false}) && sink.line(a, d);
        const auto ab = between(a, b, .5), bc = between(b, c, .5), cd = between(c, d, .5);
        const auto left = between(ab, bc, .5), right = between(bc, cd, .5);
        const auto midpoint = between(left, right, .5);
        return cubic(a, ab, left, midpoint, {ends.start, false}, depth + 1) &&
               cubic(midpoint, right, cd, d, {false, ends.end}, depth + 1);
    }
};

auto append_fill(EdgeList &list, const Path &path, Transform to_pixels) -> Result<empty, Error> {
    Curves curves{list};
    Point cursor{}, start{};
    for (const auto &command : path.commands()) {
        const auto end = command.verb == PathVerb::Close ? start : to_pixels.map(command.end);
        if (!valid_pixel(end))
            return Err(Error{Stage::DrawLimit});
        switch (command.verb) {
        case PathVerb::Move:
            if (!list.line(cursor, start))
                return Err(Error{Stage::DrawLimit});
            start = end;
            break;
        case PathVerb::Line:
        case PathVerb::Close:
            if (!list.line(cursor, end))
                return Err(Error{Stage::DrawLimit});
            break;
        case PathVerb::Quadratic: {
            const auto control = to_pixels.map(command.control1);
            if (!valid_pixel(control) || !curves.quad(cursor, control, end))
                return Err(Error{Stage::DrawLimit});
            break;
        }
        case PathVerb::Cubic: {
            const auto a = to_pixels.map(command.control1), b = to_pixels.map(command.control2);
            if (!valid_pixel(a) || !valid_pixel(b) || !curves.cubic(cursor, a, b, end))
                return Err(Error{Stage::DrawLimit});
            break;
        }
        }
        cursor = end;
    }
    if (!list.line(cursor, start))
        return Err(Error{Stage::DrawLimit});
    return Ok(empty{});
}

struct Stroker {
    EdgeList &edges;
    Transform to_pixels;
    PathStroke style;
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
        if (!valid_pixel(previous))
            return false;
        for (auto point : points) {
            const auto next = to_pixels.map(point);
            if (!valid_pixel(next) || !edges.line(previous, next))
                return false;
            previous = next;
        }
        return true;
    }

    auto wedge(Point center, Point from, Point to, Scalar angle) -> bool {
        const auto slices = f64(angle / arc_step).ceil().to_primitive();
        if (!finite(slices) || slices > max_path_edges.to_primitive())
            return false;
        const auto count = static_cast<unsigned>(slices);
        const auto pivot = to_pixels.map(center);
        auto previous = to_pixels.map(add(center, scale(from, radius)));
        if (!valid_pixel(pivot) || !valid_pixel(previous) || !edges.line(pivot, previous))
            return false;
        const auto side = normal(from);
        for (unsigned i = 1; i < count; ++i) {
            const f64 theta(angle * i / count);
            const auto radial = add(scale(from, theta.cos().to_primitive()), scale(side, theta.sin().to_primitive()));
            const auto next = to_pixels.map(add(center, scale(radial, radius)));
            if (!valid_pixel(next) || !edges.line(previous, next))
                return false;
            previous = next;
        }
        const auto end = to_pixels.map(add(center, scale(to, radius)));
        return valid_pixel(end) && edges.line(previous, end) && edges.line(end, pivot);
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

auto append_stroke(EdgeList &edges, const Path &path, Transform to_pixels, PathStroke style) -> Result<empty, Error> {
    const auto a = f64(to_pixels.a).abs().to_primitive(), b = f64(to_pixels.b).abs().to_primitive();
    const auto c = f64(to_pixels.c).abs().to_primitive(), d = f64(to_pixels.d).abs().to_primitive();
    const auto stretch = f64(rstd::cmp::max(a + b, c + d) * rstd::cmp::max(a + c, b + d)).sqrt().to_primitive();
    const auto radius = style.width / 2;
    if (stretch == 0 || radius == 0)
        return Ok(empty{});
    const auto radius_pixels = radius * stretch;
    if (!finite(radius_pixels))
        return Err(Error{Stage::DrawLimit});
    const auto arc_step = rstd::cmp::min(pi / 4, f64(8 * flatness / radius_pixels).sqrt().to_primitive());
    Stroker stroker{edges, to_pixels, style, radius, flatness / stretch, arc_step};
    Curves curves{stroker};
    Point cursor{}, start{};
    bool began{}, drew{};
    for (const auto &command : path.commands()) {
        const auto end = command.end;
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
            accepted = curves.quad(cursor, command.control1, end);
            drew = began = true;
            break;
        case PathVerb::Cubic:
            accepted = curves.cubic(cursor, command.control1, command.control2, end);
            drew = began = true;
            break;
        case PathVerb::Close:
            accepted = !began || (stroker.line(cursor, start) && stroker.finish(start, start, true, true));
            cursor = start;
            drew = began = false;
            if (!accepted)
                return Err(Error{Stage::DrawLimit});
            continue;
        }
        if (!accepted)
            return Err(Error{Stage::DrawLimit});
        cursor = end;
    }
    if (!stroker.finish(start, cursor, false, drew))
        return Err(Error{Stage::DrawLimit});
    return Ok(empty{});
}
} // namespace

auto append_path_edges(Vec<PathEdge> &edges, const Path &path, Transform to_pixels, Option<PathStroke> stroke)
    -> Result<empty, Error> {
    EdgeList list{edges, rstd::cmp::min(edges.len() + max_path_edges, max_frame_edges)};
    return stroke ? append_stroke(list, path, to_pixels, *stroke) : append_fill(list, path, to_pixels);
}

auto append_path_clip(Vec<PathEdge> &edges, const PathClip &clip, Transform to_world, float scale_x, float scale_y)
    -> Result<PathClipProgram, Error> {
    static_assert(PathClip::max_depth <= 16);
    static_assert(static_cast<unsigned>(PathClipKind::Empty) == 0 && static_cast<unsigned>(PathClipKind::Path) == 1 &&
                  static_cast<unsigned>(PathClipKind::Union) == 2 &&
                  static_cast<unsigned>(PathClipKind::Intersect) == 3);

    // Postfix operators refer to the same buffer as the prepared leaf edges.
    PathEdge ops[PathClip::max_nodes];
    Index count{};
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
            op.start_y = static_cast<float>(first.to_primitive());
            op.end_x = static_cast<float>((edges.len() - first).to_primitive());
            op.end_y = node.rule() == PathFillRule::EvenOdd ? 1 : 0;
        } else if (node.kind() != PathClipKind::Empty) {
            auto left = self(self, node.left());
            if (left.is_err())
                return left;
            auto right = self(self, node.right());
            if (right.is_err())
                return right;
        }
        if (count == PathClip::max_nodes)
            return Err(Error{Stage::DrawLimit});
        ops[count++] = op;
        return Ok(empty{});
    };
    const auto begin = edges.len();
    auto program = encode(encode, clip);
    if (program.is_err())
        return Err(program.unwrap_err());
    const auto first = edges.len();
    if (first == begin)
        return Ok(PathClipProgram{.empty = true});
    const auto &edge = edges[begin];
    FrameClipBounds bounds{edge.start_x, edge.start_y, edge.start_x, edge.start_y};
    auto include = [&](float x, float y) {
        bounds.left = rstd::cmp::min(bounds.left, double(x));
        bounds.top = rstd::cmp::min(bounds.top, double(y));
        bounds.right = rstd::cmp::max(bounds.right, double(x));
        bounds.bottom = rstd::cmp::max(bounds.bottom, double(y));
    };
    for (auto i = begin; i < first; ++i) {
        const auto &item = edges[i];
        include(item.start_x, item.start_y);
        include(item.end_x, item.end_y);
    }
    if (usize(count) > max_frame_edges - first)
        return Err(Error{Stage::DrawLimit});
    for (Index index{}; index < count; ++index)
        edges.push(PathEdge(ops[index]));
    return Ok(PathClipProgram{static_cast<Index>(first.to_primitive()), count,
                              static_cast<Index>((edges.len() - begin).to_primitive()), bounds});
}
} // namespace vui::gpu::detail
