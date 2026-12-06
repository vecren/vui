module vui;
import :paint.path;
import :memory;

using namespace rstd::prelude;
using rstd::cmp::max;
using rstd::cmp::min;

namespace vui {
auto StrokeDash::operator=(const StrokeDash &other) -> StrokeDash & {
    if (this != &other)
        data_ = other.data_.clone();
    return *this;
}

auto StrokeDash::create(slice<Scalar> intervals, Scalar offset) -> Result<StrokeDash, PathError> {
    if (intervals.len() > usize(max_intervals))
        return Err(PathError::Limit);
    MemoryVector<StrokeDashValue> values { memory_allocator(MemoryKind::DisplayList) };
    values.reserve(intervals.len());
    for (const auto length : intervals)
        values.push({ length });
    return create(values.as_slice(), { offset });
}

auto StrokeDash::create(slice<StrokeDashValue> intervals, StrokeDashValue offset) -> Result<StrokeDash, PathError> {
    if (intervals.len() > usize(max_intervals))
        return Err(PathError::Limit);
    if (intervals.is_empty() || !finite(offset.length))
        return Err(PathError::InvalidValue);
    Scalar sum {};
    for (const auto &interval : intervals) {
        if (!finite(interval.length) || interval.length < 0)
            return Err(PathError::InvalidValue);
        sum += interval.length;
    }
    if (!finite(2 * sum))
        return Err(PathError::InvalidValue);
    auto allocator = memory_allocator(MemoryKind::DisplayList);
    auto values = MemoryVector<StrokeDashValue>::with_capacity_in(intervals.len(), allocator.clone());
    values.extend_from_slice(intervals);
    return Ok(StrokeDash(rstd::sync::Arc<Data>::make_in(rstd::move(allocator), Data { rstd::move(values), offset })));
}

auto PathStroke::clone() const -> PathStroke {
    return { width, cap, join, miter_limit, dashes ? Some(StrokeDash(*dashes)) : Option<StrokeDash> {}, path_length, non_scaling };
}

auto PathStroke::bounds(Rect path_bounds, Transform to_world) const -> Rect {
    constexpr Scalar square_extent = 1.4142135623730951;
    const auto cap_extent = cap == StrokeCap::Square ? square_extent : 1;
    const auto extent = join == StrokeJoin::Miter ? max(miter_limit, cap_extent) : cap_extent;
    const auto spread = (width / 2) * extent;
    auto x = spread, y = spread;
    if (non_scaling) {
        if (const auto inverse = to_world.inverse()) {
            x *= f64(inverse->a).hypot(f64(inverse->c)).to_primitive();
            y *= f64(inverse->b).hypot(f64(inverse->d)).to_primitive();
        }
    }
    return { path_bounds.x - x, path_bounds.y - y, path_bounds.width + 2 * x, path_bounds.height + 2 * y };
}

auto Path::create(slice<PathCommand> commands) -> Result<Path, PathError> {
    if (commands.len() > usize(max_commands))
        return Err(PathError::Limit);
    auto valid_point = [](Point point) {
        return finite(point.x) && finite(point.y);
    };
    Point minimum {}, maximum {};
    if (!commands.is_empty())
        minimum = maximum = commands[usize()].end;
    auto include = [&](Point point) {
        minimum = { min(minimum.x, point.x), min(minimum.y, point.y) };
        maximum = { max(maximum.x, point.x), max(maximum.y, point.y) };
    };
    bool started {};
    for (const auto &command : commands) {
        if (!valid_point(command.end) || !valid_point(command.control1) || !valid_point(command.control2))
            return Err(PathError::InvalidValue);
        if (!started && command.verb != PathVerb::Move)
            return Err(PathError::InvalidCommand);
        switch (command.verb) {
        case PathVerb::Move:
            started = true;
            include(command.end);
            break;
        case PathVerb::Line:
            include(command.end);
            break;
        case PathVerb::Quadratic:
            include(command.control1);
            include(command.end);
            break;
        case PathVerb::Cubic:
            include(command.control1);
            include(command.control2);
            include(command.end);
            break;
        case PathVerb::Close:
            break;
        default:
            return Err(PathError::InvalidCommand);
        }
    }
    const Rect bounds { minimum.x, minimum.y, maximum.x - minimum.x, maximum.y - minimum.y };
    if (!bounds.valid())
        return Err(PathError::InvalidValue);
    auto allocator = memory_allocator(MemoryKind::DisplayList);
    auto values = MemoryVector<PathCommand>::with_capacity_in(commands.len(), allocator.clone());
    values.extend_from_slice(commands);
    return Ok(Path(rstd::sync::Arc<Data>::make_in(rstd::move(allocator), Data { rstd::move(values), bounds })));
}
} // namespace vui
