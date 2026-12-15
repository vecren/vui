module;
#include <rstd/macro.hpp>
module vui.render;
import :vulkan.path_clip_mesh;
import :common.memory;
import vui.path_geometry;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::gpu::detail {
namespace {
using Grid = rstd::int64_t;
constexpr Scalar grid_scale = 256;
constexpr Index absent = no_clip;

struct Node {
    PathClipKind kind;
    PathFillRule rule {};
    Index parent { absent }, left { absent }, right { absent };
    Grid winding {};
    bool inside {};
};

struct Line {
    Grid dx, dy, intercept;
    auto operator==(const Line &) const -> bool = default;
    auto x_at(Scalar y) const -> Scalar { return (Scalar(dx) * y + Scalar(intercept)) / Scalar(dy); }
};

struct Edge {
    Grid low, high;
    Line line;
    Index leaf;
    int winding;
};

auto edge_on_grid(const path_geometry::Edge &edge, Index leaf) -> Option<Edge> {
    const auto snap = [](float value) {
        return Grid(f64(value * grid_scale).round().to_primitive());
    };
    auto x0 = snap(edge.start_x), y0 = snap(edge.start_y);
    auto x1 = snap(edge.end_x), y1 = snap(edge.end_y);
    if (y0 == y1)
        return None();
    const int winding = y0 < y1 ? 1 : -1;
    if (winding < 0) {
        rstd::mem::swap(x0, x1);
        rstd::mem::swap(y0, y1);
    }
    const auto dx = x1 - x0, dy = y1 - y0;
    auto a = dy, b = dx < 0 ? -dx : dx;
    while (b) {
        auto remainder = a % b;
        a = b;
        b = remainder;
    }
    // A canonical line makes coincident segments share x even if their endpoints differ.
    // Core bounds pixel coordinates to 2^22, keeping the integer products in range.
    const Line line { dx / a, dy / a, (dy / a) * x0 - (dx / a) * y0 };
    return Some(Edge { y0, y1, line, leaf, winding });
}

struct Span {
    Index left, right;
    Scalar low, high;
    auto key_less(const Span &other) const -> bool {
        return left == other.left ? right < other.right : left < other.left;
    }
};

class ClipSweep {
    MemoryVector<Node> nodes_ = frame_vector<Node>();
    MemoryVector<Edge> edges_ = frame_vector<Edge>();
    MemoryVector<Index> active_ = frame_vector<Index>();
    struct CrossingEdge {
        Index index;
        Scalar low_x, high_x;
    };
    MemoryVector<CrossingEdge> projected_ = frame_vector<CrossingEdge>();
    MemoryVector<CrossingEdge> top_order_ = frame_vector<CrossingEdge>();
    MemoryVector<Index> order_ = frame_vector<Index>();
    MemoryVector<Scalar> cuts_ = frame_vector<Scalar>();
    MemoryVector<Span> open_ = frame_vector<Span>();
    MemoryVector<Span> next_ = frame_vector<Span>();
    PathMesh mesh_;
    usize max_vertices_;
    Index roots_ {}, inside_roots_ {};

    auto add(const PathClip &clip, Transform world, float scale_x, float scale_y, Index parent)
        -> Result<Index, Error> {
        if (nodes_.len() >= usize(absent))
            return Err(Error::limit_exceeded("path_clip_nodes"_str, nodes_.len(), absent));
        const auto index = Index(nodes_.len().to_primitive());
        const auto kind = clip.kind();
        nodes_.push({ .kind = kind, .parent = parent });
        if (kind == PathClipKind::Empty)
            return Ok(index);
        if (kind != PathClipKind::Path) {
            const auto left = rstd_try(add(clip.left(), world, scale_x, scale_y, index));
            const auto right = rstd_try(add(clip.right(), world, scale_x, scale_y, index));
            nodes_[usize(index)].left = left;
            nodes_[usize(index)].right = right;
            return Ok(index);
        }

        nodes_[usize(index)].rule = clip.rule();
        world = world * clip.transform();
        const Transform pixels { Scalar(float(world.a)) * scale_x, Scalar(float(world.b)) * scale_y, Scalar(float(world.c)) * scale_x, Scalar(float(world.d)) * scale_y, Scalar(float(world.tx)) * scale_x, Scalar(float(world.ty)) * scale_y };
        const auto geometry = rstd_try(path_geometry::flatten(clip.geometry(), pixels, None()),
                                       Err(Error::limit_exceeded(_e.limit, _e.actual, _e.maximum)));
        const auto max_edges = rstd::cmp::min(usize(absent), usize::MAX / usize(2));
        if (geometry.edges.len() > max_edges - edges_.len())
            return Err(Error::limit_exceeded("path_clip_flattened_edges"_str,
                                             Serial(edges_.len().to_primitive()) + geometry.edges.len().to_primitive(),
                                             max_edges));
        for (const auto &edge : geometry.edges)
            if (auto snapped = edge_on_grid(edge, index))
                edges_.push(snapped.unwrap());
        return Ok(index);
    }

    void cross(const Edge &edge) {
        auto index = edge.leaf;
        auto &leaf = nodes_[usize(index)];
        leaf.winding += edge.winding;
        auto inside = leaf.rule == PathFillRule::EvenOdd ? leaf.winding % 2 != 0 : leaf.winding != 0;
        for (;;) {
            auto &node = nodes_[usize(index)];
            if (node.inside == inside)
                return;
            node.inside = inside;
            if (node.parent == absent) {
                if (inside)
                    ++inside_roots_;
                else
                    --inside_roots_;
                return;
            }
            index = node.parent;
            auto &parent = nodes_[usize(index)];
            const auto a = nodes_[usize(parent.left)].inside, b = nodes_[usize(parent.right)].inside;
            inside = parent.kind == PathClipKind::Union ? a || b : a && b;
        }
    }

    auto triangle(PathVertex a, PathVertex b, PathVertex c) -> Result<empty, Error> {
        const auto area = (Scalar(b.x) - a.x) * (Scalar(c.y) - a.y) - (Scalar(b.y) - a.y) * (Scalar(c.x) - a.x);
        if (area == 0)
            return Ok(empty {});
        const auto count = mesh_.vertices.len().to_primitive() + 3;
        if (count > max_vertices_.to_primitive())
            return Err(Error::limit_exceeded("path_clip_mesh_vertices"_str, count, max_vertices_));
        if (mesh_.vertices.is_empty())
            mesh_.bounds = { a.x, a.y, a.x, a.y };
        const PathVertex vertices[] { a, b, c };
        for (auto v : vertices) {
            auto &bounds = mesh_.bounds;
            bounds = { rstd::min(bounds.left, Scalar(v.x)), rstd::min(bounds.top, Scalar(v.y)), rstd::cmp::max(bounds.right, Scalar(v.x)), rstd::cmp::max(bounds.bottom, Scalar(v.y)) };
            mesh_.vertices.push(PathVertex(v));
        }
        return Ok(empty {});
    }

    auto emit(const Span &span) -> Result<empty, Error> {
        const auto &left = edges_[usize(span.left)].line, &right = edges_[usize(span.right)].line;
        auto at = [&](Scalar y, PathVertex &a, PathVertex &b) {
            auto x0 = left.x_at(y), x1 = right.x_at(y);
            if (x0 > x1)
                x0 = x1 = x0 + (x1 - x0) / 2;
            a = { float(x0 / grid_scale), float(y / grid_scale) };
            b = { float(x1 / grid_scale), a.y };
        };
        PathVertex a, b, c, d;
        at(span.low, a, b);
        at(span.high, c, d);
        rstd_try(triangle(a, b, c));
        return triangle(b, d, c);
    }

    auto publish_band(Scalar low, Scalar high) -> Result<empty, Error> {
        next_.clear();
        Index left { absent };
        for (usize first {}; first < order_.len();) {
            const auto index = order_[first++];
            const auto &edge = edges_[usize(index)];
            const auto before = inside_roots_ == roots_;
            cross(edge);
            while (first < order_.len() && edges_[usize(order_[first])].line == edge.line)
                cross(edges_[usize(order_[first++])]);
            const auto after = inside_roots_ == roots_;
            if (after && !before)
                left = index;
            else if (before && !after)
                next_.push({ left, index, low, high });
        }
        if (inside_roots_ != 0)
            return Err(Error(Stage::Record));

        // Keep a trapezoid open while its two edges still bound the same span.
        rstd::slice_::sort_unstable_by(next_.as_mut_slice().as_mut_ref(),
                                       [](const Span &a, const Span &b) {
                                           return a.key_less(b);
                                       });
        usize prev {};
        for (auto &span : next_) {
            while (prev < open_.len() && open_[prev].key_less(span))
                rstd_try(emit(open_[prev++]));
            if (prev < open_.len() && !span.key_less(open_[prev])) {
                span.low = open_[prev++].low;
            }
        }
        while (prev < open_.len())
            rstd_try(emit(open_[prev++]));
        rstd::mem::swap(open_, next_);
        return Ok(empty {});
    }

    auto scan(Scalar low, Scalar high) -> Result<empty, Error> {
        if (active_.is_empty()) {
            order_.clear();
            return publish_band(low, high);
        }
        projected_.clear();
        for (auto index : active_) {
            const auto &line = edges_[usize(index)].line;
            projected_.push({ index, line.x_at(low), line.x_at(high) });
        }
        const auto low_less = [](const CrossingEdge &a, const CrossingEdge &b) {
            if (a.low_x != b.low_x)
                return a.low_x < b.low_x;
            if (a.high_x != b.high_x)
                return a.high_x < b.high_x;
            return a.index < b.index;
        };
        const auto high_less = [](const CrossingEdge &a, const CrossingEdge &b) {
            if (a.high_x != b.high_x)
                return a.high_x < b.high_x;
            if (a.low_x != b.low_x)
                return a.low_x < b.low_x;
            return a.index < b.index;
        };
        rstd::slice_::sort_unstable_by(projected_.as_mut_slice().as_mut_ref(), low_less);
        top_order_.clear();
        cuts_.clear();
        // The edges that reverse order between the two ends cross within this band.
        for (const auto &entry : projected_) {
            top_order_.push(CrossingEdge(entry));
            auto pos = top_order_.len() - usize(1);
            while (pos != usize() && high_less(entry, top_order_[pos - usize(1)])) {
                const auto &previous = top_order_[pos - usize(1)];
                const auto bottom_gap = entry.low_x - previous.low_x;
                const auto top_gap = previous.high_x - entry.high_x;
                if (bottom_gap > 0 && top_gap > 0) {
                    const auto y = low + (high - low) * (bottom_gap / (bottom_gap + top_gap));
                    if (y > low && y < high)
                        cuts_.push(Scalar(y));
                }
                top_order_[pos--] = previous;
            }
            top_order_[pos] = entry;
        }

        order_.clear();
        for (const auto &entry : projected_)
            order_.push(Index(entry.index));
        const auto visit = [&](Scalar start, Scalar finish) -> Result<empty, Error> {
            if (float(start / grid_scale) == float(finish / grid_scale))
                return Ok(empty {});
            if (!cuts_.is_empty()) {
                const auto middle = start + (finish - start) / 2;
                rstd::slice_::sort_unstable_by(order_.as_mut_slice().as_mut_ref(), [&](Index a, Index b) {
                    const auto x = edges_[usize(a)].line.x_at(middle), y = edges_[usize(b)].line.x_at(middle);
                    return x == y ? a < b : x < y;
                });
            }
            return publish_band(start, finish);
        };
        if (cuts_.is_empty())
            return visit(low, high);
        rstd::slice_::sort_unstable(cuts_.as_mut_slice().as_mut_ref());
        auto start = low;
        for (auto cut : cuts_) {
            rstd_try(visit(start, cut));
            start = cut;
        }
        return visit(start, high);
    }

  public:
    explicit ClipSweep(usize max_vertices) : max_vertices_(max_vertices) {}

    auto add_root(const ClipInstance &clip, float scale_x, float scale_y) -> Result<empty, Error> {
        (void)rstd_try(add(*clip.path, clip.transform, scale_x, scale_y, absent));
        ++roots_;
        return Ok(empty {});
    }

    auto finish() -> Result<Option<PathMesh>, Error> {
        if (!roots_)
            return Ok(None<PathMesh>());
        rstd::slice_::sort_unstable_by_key(edges_.as_mut_slice().as_mut_ref(), [](const Edge &edge) {
            return edge.low;
        });
        auto endpoints = MemoryVector<Grid>::with_capacity_in(edges_.len() * usize(2),
                                                              memory_allocator(MemoryKind::RenderFrame));
        for (const auto &edge : edges_) {
            endpoints.push(Grid(edge.low));
            endpoints.push(Grid(edge.high));
        }
        rstd::slice_::sort_unstable(endpoints.as_mut_slice().as_mut_ref());
        usize next_edge {};
        for (usize i { 1 }; i < endpoints.len(); ++i) {
            const auto low = endpoints[i - usize(1)], high = endpoints[i];
            if (low == high)
                continue;
            active_.retain([&](Index index) {
                return edges_[usize(index)].high > low;
            });
            while (next_edge < edges_.len() && edges_[next_edge].low == low)
                active_.push(Index((next_edge++).to_primitive()));
            rstd_try(scan(Scalar(low), Scalar(high)));
        }
        for (const auto &span : open_)
            rstd_try(emit(span));
        return Ok(Some(rstd::move(mesh_)));
    }
};
} // namespace

auto make_path_clip_mesh(slice<ClipInstance> clips, Index index, float scale_x, float scale_y, usize max_vertices)
    -> Result<Option<PathMesh>, Error> {
    ClipSweep sweep(max_vertices);
    auto remaining = clips.len();
    for (; index != no_clip; --remaining) {
        if (remaining == usize() || usize(index) >= clips.len())
            return Err(Error(Stage::Record));
        const auto &source = clips[usize(index)];
        index = source.parent;
        if (!source.path)
            continue;
        if (source.path->kind() == PathClipKind::Empty)
            return Ok(Some(PathMesh {}));
        rstd_try(sweep.add_root(source, scale_x, scale_y));
    }
    return sweep.finish();
}
} // namespace vui::gpu::detail
