module;
#include <rstd/macro.hpp>
module vui.render:webgpu.geometry;
import vui;
import vui.path_geometry;
import rstd;
import wasmto;

using namespace rstd::prelude;
using namespace rstd::literals;
using wasmto::JsError;

namespace vui::gpu {
struct Coverage {
    FrameClipBounds bounds;
    u32 x {}, y {}, stride {}, offset {};

    auto empty() const -> bool { return bounds.empty(); }
};

namespace geometry {
using rstd::cmp::max;
using rstd::cmp::min;
using Status = Result<empty, JsError>;
constexpr Index subrows = 8;
// Mask offsets are carried by exact integer values in a float instance attribute.
constexpr Index max_words = 1u << 24;

auto fail(ref<str> message) -> JsError { return JsError(wasmto::JsValue::error(message)); }

auto map_bounds(Rect r, Transform t) -> FrameClipBounds {
    const auto origin = t.map({ r.x, r.y });
    const auto ax = t.a * r.width, ay = t.b * r.width, bx = t.c * r.height, by = t.d * r.height;
    return { origin.x + min(0., ax) + min(0., bx), origin.y + min(0., ay) + min(0., by), origin.x + max(0., ax) + max(0., bx), origin.y + max(0., ay) + max(0., by) };
}

auto flatten(const Path &path, Transform transform, const Option<PathStroke> &stroke,
             Transform scale) -> Result<path_geometry::Geometry, JsError> {
    auto result = path_geometry::flatten(path, scale * transform, stroke, scale.a, scale.d);
    if (result.is_err()) {
        const auto e = result.unwrap_err();
        return Err(fail(rstd::format("Vui path exceeds {}", e.limit).as_str()));
    }
    return Ok(rstd::move(result).unwrap());
}

auto outline(const Shape &shape) -> Result<Path, JsError> {
    const auto &r = shape.bounds;
    const auto radius = [&](Scalar corner) -> Point {
        if (shape.kind == ShapeKind::Ellipse)
            return { r.width / 2, r.height / 2 };
        return { corner, corner };
    };
    const auto tl = radius(shape.radii.top_left), tr = radius(shape.radii.top_right),
               br = radius(shape.radii.bottom_right), bl = radius(shape.radii.bottom_left);
    const Scalar x = r.x + r.width, y = r.y + r.height;
    Vec<PathCommand> commands;
    commands.push({ PathVerb::Move, { r.x + tl.x, r.y } });
    auto arc = [&](Point center, Point a, Point b) {
        const auto point = [&](Scalar u, Scalar v) -> Point {
            return { center.x + a.x * u + b.x * v, center.y + a.y * u + b.y * v };
        };
        commands.push({ PathVerb::Line, point(1, 0) });
        if (a == Point {} && b == Point {})
            return;
        constexpr Scalar h = .7071067811865475244, k = .265216489839544;
        commands.push({ PathVerb::Cubic, point(h, h), point(1, k), point(h * (1 + k), h * (1 - k)) });
        commands.push({ PathVerb::Cubic, point(0, 1), point(h * (1 - k), h * (1 + k)), point(k, 1) });
    };
    arc({ x - tr.x, r.y + tr.y }, { 0, -tr.y }, { tr.x, 0 });
    arc({ x - br.x, y - br.y }, { br.x, 0 }, { 0, br.y });
    arc({ r.x + bl.x, y - bl.y }, { 0, bl.y }, { -bl.x, 0 });
    arc({ r.x + tl.x, r.y + tl.y }, { -tl.x, 0 }, { 0, -tl.y });
    commands.push({ PathVerb::Close });
    return Ok(rstd_try(Path::create(commands.as_slice()), Err(fail("Invalid Vui clip outline"_str))));
}

struct ClipSource {
    Shape shape;
    Transform transform;
    Option<PathClip> path;

    auto same(const ClipSource &other) const -> bool {
        return transform == other.transform && shape == other.shape &&
               path.is_some() == other.path.is_some() && (!path || path->same_content(*other.path));
    }
};

struct Edge {
    Scalar x, top, bottom, slope;
    Index leaf;
    int winding;
};

void append_edges(Vec<Edge> &edges, const path_geometry::Geometry &geometry, Index leaf) {
    for (const auto &edge : geometry.edges) {
        if (edge.start_y == edge.end_y)
            continue;
        const bool down = edge.start_y < edge.end_y;
        const Scalar x = down ? edge.start_x : edge.end_x, y = down ? edge.start_y : edge.end_y;
        const Scalar x1 = down ? edge.end_x : edge.start_x, y1 = down ? edge.end_y : edge.start_y;
        edges.push({ x, y, y1, (x1 - x) / (y1 - y), leaf, down ? 1 : -1 });
    }
}

struct Node {
    PathClipKind kind;
    Index a { no_clip }, b { no_clip }, parent { no_clip };
    PathFillRule rule {};
};

struct Clip {
    Vec<ClipSource> chain;
    FrameClipBounds bounds;
    Vec<Node> nodes;
    Vec<Edge> edges;
    Index root { no_clip };

    auto join(PathClipKind kind, Index a, Index b) -> Index {
        const auto parent = Index(nodes.len().to_primitive());
        nodes[usize(a)].parent = parent;
        nodes[usize(b)].parent = parent;
        nodes.push({ kind, a, b });
        return parent;
    }

    auto leaf(const Path &path, PathFillRule rule, Transform t, Transform scale) -> Result<Index, JsError> {
        const auto index = Index(nodes.len().to_primitive());
        nodes.push({ .kind = PathClipKind::Path, .rule = rule });
        auto geometry = rstd_try(flatten(path, t, None(), scale));
        append_edges(edges, geometry, index);
        return Ok(index);
    }

    auto tree(const PathClip &input, Transform t, Transform scale) -> Result<Index, JsError> {
        const auto kind = input.kind();
        if (kind == PathClipKind::Path)
            return leaf(input.geometry(), input.rule(), t * input.transform(), scale);
        if (kind == PathClipKind::Empty) {
            auto index = Index(nodes.len().to_primitive());
            nodes.push({ kind });
            return Ok(index);
        }
        const auto a = rstd_try(tree(input.left(), t, scale));
        const auto b = rstd_try(tree(input.right(), t, scale));
        return Ok(join(kind, a, b));
    }

    auto prepare(Transform scale) -> Status {
        for (const auto &source : chain) {
            const auto t = source.transform;
            const auto rect = source.path ? source.path->bounds() : source.shape.bounds;
            bounds = bounds.intersect(map_bounds(rect, scale * t));
            if (bounds.empty()) {
                bounds = {};
                return Ok(empty {});
            }
            Index next;
            if (source.path)
                next = rstd_try(tree(*source.path, t, scale));
            else {
                if (source.shape.kind == ShapeKind::Rectangle &&
                    ((t.b == 0 && t.c == 0) || (t.a == 0 && t.d == 0)))
                    continue;
                auto path = rstd_try(outline(source.shape));
                next = rstd_try(leaf(path, PathFillRule::NonZero, t, scale));
            }
            root = root == no_clip ? next : join(PathClipKind::Intersect, root, next);
        }
        return Ok(empty {});
    }
};

struct Mask {
    Coverage value;
    usize words {};
    Serial frame {};
};

struct Sweep {
    struct State {
        int winding {};
        bool inside {};
    };
    struct Crossing {
        Scalar x;
        Index leaf;
        int delta;
    };

    Vec<State> state;
    Vec<Edge> edges;
    Vec<usize> active;
    Vec<Crossing> crossings;
    Vec<Scalar> delta;

    void cross(const Clip &clip, const Crossing &event, PathFillRule path_rule) {
        auto index = usize(event.leaf);
        auto &leaf = state[index];
        leaf.winding += event.delta;
        const auto rule = index == clip.nodes.len() ? path_rule : clip.nodes[index].rule;
        bool inside = rule == PathFillRule::EvenOdd ? leaf.winding % 2 != 0 : leaf.winding != 0;
        while (state[index].inside != inside) {
            state[index].inside = inside;
            if (index == clip.nodes.len() || clip.nodes[index].parent == no_clip)
                break;
            index = usize(clip.nodes[index].parent);
            const auto &parent = clip.nodes[index];
            const bool a = state[usize(parent.a)].inside, b = state[usize(parent.b)].inside;
            inside = parent.kind == PathClipKind::Union ? a || b : a && b;
        }
    }

    // The prefix sum adds the exact horizontal span length to each pixel.
    void span(Scalar left, Scalar right, Scalar weight) {
        const auto a = usize(Index(left)), b = usize(Index(right));
        const auto l = (left - Scalar(a.to_primitive())) * weight, r = (right - Scalar(b.to_primitive())) * weight;
        delta[a] += weight - l;
        delta[a + usize(1)] += l;
        delta[b] -= weight - r;
        delta[b + usize(1)] -= r;
    }

    auto raster(const Clip &clip, const path_geometry::Geometry *path, PathFillRule rule,
                Transform scale, Vec<u32> &storage, usize start) -> Result<Mask, JsError> {
        const auto bounds = path ? clip.bounds.intersect(path->bounds) : clip.bounds;
        if (bounds.empty())
            return Ok(Mask {});
        const Index x = Index(bounds.left), y = Index(bounds.top);
        const Index right = Index(f64(bounds.right).ceil().to_primitive());
        const Index bottom = Index(f64(bounds.bottom).ceil().to_primitive());
        const auto width = right - x, height = bottom - y, stride = (width + 3) / 4;
        const auto count = Serial(stride) * height;
        if (count > max_words - start.to_primitive())
            return Err(fail("Vui WebGPU coverage storage exhausted"_str));
        const auto end = start + usize(count);
        if (storage.len() < end)
            storage.resize(end, u32 {});
        edges.clear();
        for (const auto &edge : clip.edges)
            if (edge.top < bounds.bottom && edge.bottom > bounds.top)
                edges.push(Edge(edge));
        if (path)
            append_edges(edges, *path, Index(clip.nodes.len().to_primitive()));
        if (edges.is_empty())
            return Ok(Mask {});
        rstd::slice_::sort_unstable_by(edges.as_mut_slice().as_mut_ref(), [](const Edge &a, const Edge &b) {
            return a.top < b.top;
        });
        state.clear();
        state.resize_with(clip.nodes.len() + usize(1), [] {
            return State {};
        });
        active.clear();
        usize next {}, word = start;
        delta.resize(usize(width) + usize(2), 0.);
        bool any {};
        for (Index row = y; row < bottom; ++row) {
            for (auto &value : delta)
                value = 0;
            for (Index sample = 0; sample < subrows; ++sample) {
                const auto top = max(bounds.top, Scalar(row) + Scalar(sample) / subrows);
                const auto end_y = min(bounds.bottom, Scalar(row) + Scalar(sample + 1) / subrows);
                if (top >= end_y)
                    continue;
                const auto scan = (top + end_y) / 2;
                active.retain([&](usize i) {
                    return edges[i].bottom > scan;
                });
                while (next < edges.len() && edges[next].top <= scan) {
                    if (edges[next].bottom > scan)
                        active.push(usize(next));
                    ++next;
                }
                if (active.is_empty())
                    continue;
                crossings.clear();
                for (auto i : active) {
                    const auto &edge = edges[i];
                    crossings.push({ edge.x + (scan - edge.top) * edge.slope, edge.leaf, edge.winding });
                }
                rstd::slice_::sort_unstable_by(crossings.as_mut_slice().as_mut_ref(),
                                               [](const Crossing &a, const Crossing &b) {
                                                   return a.x < b.x;
                                               });
                Scalar from = bounds.left;
                for (const auto &event : crossings) {
                    const auto to = min(bounds.right, max(bounds.left, event.x));
                    if (to > from && (clip.root == no_clip || state[usize(clip.root)].inside) &&
                        (!path || state[clip.nodes.len()].inside))
                        span(from - x, to - x, end_y - top);
                    cross(clip, event, rule);
                    from = to;
                }
            }
            Scalar sum {};
            Index packed {};
            for (Index column = 0; column < width; ++column) {
                sum += delta[usize(column)];
                const auto coverage = Index(min(1., max(0., sum)) * 255 + .5);
                packed |= coverage << ((column % 4) * 8);
                if (column % 4 == 3 || column == width - 1) {
                    any |= packed != 0;
                    storage[word++] = u32(packed);
                    packed = 0;
                }
            }
        }
        if (!any)
            return Ok(Mask { .words = usize(count) });
        FrameClipBounds logical { x / scale.a, y / scale.d, right / scale.a, bottom / scale.d };
        return Ok(Mask { { logical, u32(x), u32(y), u32(stride), start.as_cast<u32>() }, usize(count) });
    }
};

struct ClipEntry {
    Clip clip;
    Serial revision {}, visited {};
    Mask mask;

    auto matches(slice<ClipSource> sources) const -> bool {
        if (sources.len() != clip.chain.len())
            return false;
        for (usize i {}; i < sources.len(); ++i)
            if (!sources[i].same(clip.chain[i]))
                return false;
        return true;
    }
};

struct PathEntry {
    Path path;
    Option<PathStroke> stroke;
    PathFillRule rule;
    Transform transform;
    usize clip;
    Serial revision;
    Mask mask;

    auto same_stroke(const Option<PathStroke> &other) const -> bool {
        if (!stroke || !other)
            return stroke.is_some() == other.is_some();
        const auto &a = *stroke;
        const auto &b = *other;
        return a.width == b.width && a.cap == b.cap && a.join == b.join &&
               a.miter_limit == b.miter_limit && a.path_length == b.path_length &&
               a.non_scaling == b.non_scaling && a.dashes.is_some() == b.dashes.is_some() &&
               (!a.dashes || a.dashes->intervals().as_raw_ptr() == b.dashes->intervals().as_raw_ptr());
    }
};
} // namespace geometry

class Geometry {
    Transform scale_;
    PixelSize pixels_;
    slice<ClipInstance> clips_;
    Serial frame_ {};
    Vec<Option<geometry::ClipEntry>> prepared_;
    Vec<geometry::PathEntry> paths_;
    Vec<u32> words_;
    usize cursor_ {}, draw_ {}, unchanged_ {}, uploaded_ {};
    bool cached_clips_ {};
    geometry::Sweep sweep_;

    auto lookup(Index index) -> Result<usize, JsError> {
        if (index != no_clip && usize(index) >= clips_.len())
            return Err(geometry::fail("Invalid Vui clip index"_str));
        const auto slot = index == no_clip ? clips_.len() : usize(index);
        auto &entry = prepared_[slot];
        if (entry && entry->visited == frame_)
            return Ok(usize(slot));

        geometry::Clip clip;
        clip.bounds = { 0, 0, Scalar(pixels_.width), Scalar(pixels_.height) };
        for (usize depth {}; index != no_clip; ++depth) {
            if (usize(index) >= clips_.len() || depth >= clips_.len())
                return Err(geometry::fail("Invalid Vui clip chain"_str));
            const auto &source = clips_[usize(index)];
            clip.chain.push({ source.shape.normalized(), source.transform, source.path ? Some(PathClip(*source.path)) : Option<PathClip> {} });
            index = source.parent;
        }
        if (!entry || !entry->matches(clip.chain.as_slice())) {
            rstd_try(clip.prepare(scale_));
            entry = Some(geometry::ClipEntry { rstd::move(clip), frame_ });
        }
        entry->visited = frame_;
        return Ok(usize(slot));
    }

    // A prefix of the previous frame remains reusable until a differently sized mask shifts it.
    auto reusable(const geometry::Mask &mask) const -> bool {
        return mask.frame && mask.frame + 1 == frame_ && mask.value.offset.as_cast<usize>() == cursor_;
    }

    auto publish(geometry::Mask &mask) -> Coverage {
        mask.frame = frame_;
        cursor_ += mask.words;
        return mask.value;
    }

    auto raster(const geometry::Clip &clip, const path_geometry::Geometry *path, PathFillRule rule)
        -> Result<geometry::Mask, JsError> {
        unchanged_ = rstd::min(unchanged_, cursor_);
        return sweep_.raster(clip, path, rule, scale_, words_, cursor_);
    }

  public:
    void begin(Size logical, PixelSize pixels, slice<ClipInstance> clips) {
        const Transform scale { pixels.width / logical.width, 0, 0, pixels.height / logical.height };
        if (scale_ != scale || pixels_ != pixels) {
            prepared_.clear();
            paths_.clear();
        }
        ++frame_;
        scale_ = scale;
        pixels_ = pixels;
        clips_ = clips;
        prepared_.resize_with(clips.len() + usize(1), [] {
            return Option<geometry::ClipEntry> {};
        });
        cached_clips_ = false;
        for (auto &entry : prepared_) {
            if (entry && entry->visited + 1 != frame_)
                entry = None();
            if (entry && entry->mask.words != usize {} && entry->mask.frame + 1 == frame_)
                cached_clips_ = true;
        }
        if (paths_.len() > draw_)
            paths_.truncate(draw_);
        draw_ = {};
        cursor_ = usize(1);
        unchanged_ = rstd::exchange(uploaded_, usize {});
        if (words_.is_empty())
            words_.push(u32 {});
    }

    auto has_cached_clips() const -> bool { return cached_clips_; }

    // Place unchanged clips before variable-sized masks, without changing draw order.
    auto retain_clip(Index index) -> geometry::Status {
        if (index == no_clip || usize(index) >= clips_.len())
            return Ok(empty {});
        const auto &entry = prepared_[usize(index)];
        if (!entry || entry->visited == frame_ || entry->mask.words == usize {} || entry->mask.frame + 1 != frame_)
            return Ok(empty {});
        const auto slot = rstd_try(lookup(index));
        if (prepared_[slot]->revision != frame_)
            rstd_try(clip(index));
        return Ok(empty {});
    }

    auto clip(Index index) -> Result<Coverage, JsError> {
        const auto slot = rstd_try(lookup(index));
        auto &entry = *prepared_[slot];
        if (entry.mask.frame == frame_)
            return Ok(Coverage(entry.mask.value));
        if (entry.clip.root == no_clip) {
            const auto b = entry.clip.bounds;
            entry.mask.value.bounds = { b.left / scale_.a, b.top / scale_.d, b.right / scale_.a, b.bottom / scale_.d };
        } else if (!reusable(entry.mask))
            entry.mask = rstd_try(raster(entry.clip, nullptr, PathFillRule::NonZero));
        return Ok(publish(entry.mask));
    }

    auto path(const auto &item, Transform transform, Index index) -> Result<Coverage, JsError> {
        const auto slot = rstd_try(lookup(index));
        const auto &entry = *prepared_[slot];
        const auto &bounds = entry.clip.bounds;
        if (bounds.empty())
            return Ok(Coverage {});
        const auto rule = item.stroke ? PathFillRule::NonZero : item.rule;
        if (draw_ < paths_.len()) {
            auto &saved = paths_[draw_];
            if (saved.clip == slot && saved.revision == entry.revision && saved.rule == rule &&
                saved.transform == transform && reusable(saved.mask) && saved.path == item.path &&
                saved.same_stroke(item.stroke)) {
                ++draw_;
                return Ok(publish(saved.mask));
            }
        }
        auto geometry = rstd_try(geometry::flatten(item.path, transform, item.stroke, scale_));
        auto mask = rstd_try(raster(entry.clip, &geometry, rule));
        geometry::PathEntry saved { item.path, item.stroke ? Some(item.stroke->clone()) : Option<PathStroke> {}, rule, transform, slot, entry.revision, mask };
        if (draw_ == paths_.len())
            paths_.push(rstd::move(saved));
        else
            paths_[draw_] = rstd::move(saved);
        return Ok(publish(paths_[draw_++].mask));
    }

    auto data() const -> slice<u32> { return words_.as_slice().subslice(usize {}, cursor_); }
    auto unchanged() const -> usize { return rstd::min(unchanged_, cursor_); }
    void uploaded() { uploaded_ = cursor_; }
};
} // namespace vui::gpu
