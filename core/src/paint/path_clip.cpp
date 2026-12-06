module vui;
import :paint.path_clip;
import :memory;

using namespace rstd::prelude;
using rstd::cmp::max;
using rstd::cmp::min;

namespace vui {
struct PathClip::Data {
    PathClipKind kind;
    Rect bounds;
    Option<Path> geometry;
    Transform transform;
    PathFillRule rule {};
    Option<PathClip> left, right;
    Index nodes { 1 }, depth { 1 };
};

PathClip::PathClip() = default;
PathClip::PathClip(rstd::sync::Arc<Data> data) : data_(Some(rstd::move(data))) {}
PathClip::PathClip(const PathClip &other) {
    if (other.data_)
        data_ = Some(other.data_->clone());
}
auto PathClip::operator=(const PathClip &other) -> PathClip & {
    if (this != &other)
        *this = PathClip(other);
    return *this;
}
PathClip::PathClip(PathClip &&) noexcept = default;
auto PathClip::operator=(PathClip &&) noexcept -> PathClip & = default;
PathClip::~PathClip() = default;

auto PathClip::empty() -> PathClip { return PathClip(); }

auto PathClip::path(Path value, PathFillRule rule, Transform transform) -> Result<PathClip, UiError> {
    if (!transform.valid() || (rule != PathFillRule::NonZero && rule != PathFillRule::EvenOdd))
        return Err(UiError::InvalidValue);

    const auto local = value.bounds();
    if (local.width == 0 || local.height == 0)
        return Ok(empty());

    const auto origin = transform.map({ local.x, local.y });
    const auto width_corner = transform.map({ local.x + local.width, local.y });
    const auto height_corner = transform.map({ local.x, local.y + local.height });
    const auto opposite = transform.map({ local.x + local.width, local.y + local.height });
    auto left = origin.x, right = origin.x, top = origin.y, bottom = origin.y;
    for (const auto point : { origin, width_corner, height_corner, opposite }) {
        if (!finite(point.x) || !finite(point.y))
            return Err(UiError::InvalidValue);
        left = min(left, point.x);
        right = max(right, point.x);
        top = min(top, point.y);
        bottom = max(bottom, point.y);
    }
    const Rect bounds { left, top, right - left, bottom - top };
    if (!bounds.valid())
        return Err(UiError::InvalidValue);
    if (bounds.width == 0 || bounds.height == 0)
        return Ok(empty());

    return Ok(PathClip(rstd::sync::Arc<Data>::make_in(memory_allocator(MemoryKind::DisplayList), Data { .kind = PathClipKind::Path,
                                                          .bounds = bounds,
                                                          .geometry = Some(rstd::move(value)),
                                                          .transform = transform,
                                                          .rule = rule })));
}

auto PathClip::combine(PathClipKind kind, PathClip left, PathClip right) -> Result<PathClip, UiError> {
    const bool union_bounds = kind == PathClipKind::Union;
    if (!left.data_ || !right.data_) {
        if (!union_bounds)
            return Ok(empty());
        return Ok(left.data_ ? rstd::move(left) : rstd::move(right));
    }
    if (left.same_content(right))
        return Ok(rstd::move(left));

    const auto a = left.bounds(), b = right.bounds();
    const auto x = union_bounds ? min(a.x, b.x) : max(a.x, b.x);
    const auto y = union_bounds ? min(a.y, b.y) : max(a.y, b.y);
    const auto a_right = a.x + a.width, b_right = b.x + b.width;
    const auto a_bottom = a.y + a.height, b_bottom = b.y + b.height;
    const auto end_x = union_bounds ? max(a_right, b_right) : min(a_right, b_right);
    const auto end_y = union_bounds ? max(a_bottom, b_bottom) : min(a_bottom, b_bottom);
    if (end_x <= x || end_y <= y)
        return Ok(empty());

    const Rect bounds { x, y, end_x - x, end_y - y };
    if (!bounds.valid())
        return Err(UiError::InvalidValue);
    const auto nodes = (*left.data_)->nodes + (*right.data_)->nodes + 1;
    const auto depth = max((*left.data_)->depth, (*right.data_)->depth) + 1;
    if (nodes > max_nodes || depth > max_depth)
        return Err(UiError::Limit);
    return Ok(PathClip(rstd::sync::Arc<Data>::make_in(memory_allocator(MemoryKind::DisplayList), Data { .kind = kind,
                                                          .bounds = bounds,
                                                          .left = Some(rstd::move(left)),
                                                          .right = Some(rstd::move(right)),
                                                          .nodes = nodes,
                                                          .depth = depth })));
}

auto PathClip::unite(PathClip left, PathClip right) -> Result<PathClip, UiError> {
    return combine(PathClipKind::Union, rstd::move(left), rstd::move(right));
}

auto PathClip::intersect(PathClip left, PathClip right) -> Result<PathClip, UiError> {
    return combine(PathClipKind::Intersect, rstd::move(left), rstd::move(right));
}

auto PathClip::kind() const -> PathClipKind { return data_ ? (*data_)->kind : PathClipKind::Empty; }
auto PathClip::bounds() const -> Rect { return data_ ? (*data_)->bounds : Rect {}; }
auto PathClip::geometry() const -> const Path & { return *(*data_)->geometry; }
auto PathClip::rule() const -> PathFillRule { return (*data_)->rule; }
auto PathClip::transform() const -> Transform { return (*data_)->transform; }
auto PathClip::left() const -> const PathClip & { return *(*data_)->left; }
auto PathClip::right() const -> const PathClip & { return *(*data_)->right; }
auto PathClip::same_content(const PathClip &other) const -> bool {
    if (!data_ || !other.data_)
        return data_.is_none() && other.data_.is_none();
    return rstd::sync::Arc<Data>::ptr_eq(*data_, *other.data_);
}
} // namespace vui
