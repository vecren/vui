module vui.render;
import :vulkan.path_mesh;
import :vulkan.memory;
import vui.path_geometry;

using namespace rstd::prelude;

namespace vui::gpu::detail {
namespace {
auto start(const path_geometry::Edge &edge) -> Point { return { edge.start_x, edge.start_y }; }
auto end(const path_geometry::Edge &edge) -> Point { return { edge.end_x, edge.end_y }; }
auto subtract(Point a, Point b) -> Point { return { a.x - b.x, a.y - b.y }; }
auto direction(const path_geometry::Edge &edge) -> Point { return subtract(end(edge), start(edge)); }
auto cross(Point a, Point b) -> Scalar { return a.x * b.y - a.y * b.x; }

auto upper_half(Point v) -> bool { return v.y > 0 || (v.y == 0 && v.x > 0); }

auto is_convex(slice<path_geometry::Edge> edges) -> bool {
    if (edges.len() < usize(3))
        return false;
    const auto origin = start(edges[usize()]);
    const auto &tail = edges[edges.len() - usize(1)];
    auto previous = direction(tail);
    auto cursor = end(tail);
    unsigned half_plane_changes {};
    int winding {};
    for (const auto &edge : edges) {
        if (start(edge) != cursor || (cursor == origin && &edge != &edges[usize()]))
            return false;
        cursor = end(edge);
        const auto current = direction(edge);
        const auto left = previous.x * current.y, right = previous.y * current.x;
        const auto turn = left - right;
        // Ambiguous turns are safe to render with stencil, but not with a direct fan.
        const auto error = (f64(left).abs() + f64(right).abs()).to_primitive() * 1e-15;
        if (turn == 0 && error == 0) {
            if (previous.x * current.x + previous.y * current.y <= 0)
                return false;
        } else {
            if (f64(turn).abs().to_primitive() <= error)
                return false;
            const int sign = turn > 0 ? 1 : -1;
            if (winding != 0 && sign != winding)
                return false;
            winding = sign;
        }
        half_plane_changes += upper_half(previous) != upper_half(current);
        previous = current;
    }
    // Consistent turns must make exactly one revolution; stars can turn consistently more than once.
    return winding != 0 && half_plane_changes == 2;
}

auto vertex(Point point) -> PathVertex { return { static_cast<float>(point.x), static_cast<float>(point.y) }; }
} // namespace

auto make_path_mesh(const Path &path, Transform linear_to_pixels, const Option<PathStroke> &stroke, Scalar raster_x,
                    Scalar raster_y) -> Result<PathMesh, Error> {
    linear_to_pixels.tx = linear_to_pixels.ty = 0;
    auto flattened = path_geometry::flatten(path, linear_to_pixels, stroke, raster_x, raster_y);
    if (flattened.is_err()) {
        const auto failure = flattened.unwrap_err();
        return Err(Error::limit_exceeded(failure.limit, failure.actual, failure.maximum));
    }
    const auto geometry = flattened.unwrap();
    const auto edges = geometry.edges.as_slice();
    PathMesh mesh { .vertices = cache_vector<PathVertex>(), .bounds = geometry.bounds, .convex = !stroke && is_convex(edges) };
    Point origin;
    bool need_origin = true;
    for (const auto &edge : edges) {
        const auto a = start(edge), b = end(edge);
        if (need_origin)
            origin = a;
        // In a signed fan, overlaps cancel without changing the contour's winding.
        if (cross(subtract(a, origin), subtract(b, origin)) != 0) {
            mesh.vertices.push(vertex(origin));
            mesh.vertices.push(vertex(a));
            mesh.vertices.push(vertex(b));
        }
        need_origin = b == origin;
    }
    return Ok(rstd::move(mesh));
}
} // namespace vui::gpu::detail
