module vui.render;
import :path;

using namespace rstd::prelude;

namespace vui::gpu::detail {
namespace {
constexpr double max_coordinate = 0x1p22;
constexpr double flatness_squared = 0.125 * 0.125;
constexpr unsigned max_subdivision = 16;
constexpr usize max_path_edges{4096}, max_frame_edges{65536};

auto between(Point a, Point b, Scalar t) -> Point { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; }

auto near(Point a, Point b) -> bool {
    const auto x = a.x - b.x, y = a.y - b.y;
    return x * x + y * y <= flatness_squared;
}

auto valid_pixel(Point point) -> bool {
    return f64(point.x).abs() <= f64(max_coordinate) && f64(point.y).abs() <= f64(max_coordinate);
}

struct EdgeList {
    Vec<PathEdge> &edges;
    usize limit;
    unsigned curve_budget{16384};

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

    auto quad(Point a, Point b, Point c, unsigned depth = 0) -> bool {
        if (!curve_budget)
            return false;
        --curve_budget;
        if (a.y == b.y && b.y == c.y)
            return true;
        if (near(b, between(a, c, .5)))
            return line(a, c);
        if (depth == max_subdivision)
            return false;
        const auto ab = between(a, b, .5), bc = between(b, c, .5);
        const auto midpoint = between(ab, bc, .5);
        return quad(a, ab, midpoint, depth + 1) && quad(midpoint, bc, c, depth + 1);
    }

    auto cubic(Point a, Point b, Point c, Point d, unsigned depth = 0) -> bool {
        if (!curve_budget)
            return false;
        --curve_budget;
        if (a.y == b.y && b.y == c.y && c.y == d.y)
            return true;
        if (near(b, between(a, d, 1.0 / 3)) && near(c, between(a, d, 2.0 / 3)))
            return line(a, d);
        if (depth == max_subdivision)
            return false;
        const auto ab = between(a, b, .5), bc = between(b, c, .5), cd = between(c, d, .5);
        const auto left = between(ab, bc, .5), right = between(bc, cd, .5);
        const auto midpoint = between(left, right, .5);
        return cubic(a, ab, left, midpoint, depth + 1) && cubic(midpoint, right, cd, d, depth + 1);
    }
};
} // namespace

auto append_path_edges(Vec<PathEdge> &edges, const Path &path, Transform to_pixels) -> Result<empty, Error> {
    EdgeList list{edges, rstd::cmp::min(edges.len() + max_path_edges, max_frame_edges)};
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
            if (!valid_pixel(control) || !list.quad(cursor, control, end))
                return Err(Error{Stage::DrawLimit});
            break;
        }
        case PathVerb::Cubic: {
            const auto a = to_pixels.map(command.control1), b = to_pixels.map(command.control2);
            if (!valid_pixel(a) || !valid_pixel(b) || !list.cubic(cursor, a, b, end))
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
} // namespace vui::gpu::detail
