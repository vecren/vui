export module vui:paint.path;
import :types;

using namespace rstd::prelude;

export namespace vui {
enum class PathVerb { Move, Line, Quadratic, Cubic, Close };
struct PathCommand {
    PathVerb verb{};
    Point end{}, control1{}, control2{};
    friend auto operator==(const PathCommand &, const PathCommand &) -> bool = default;
};
enum class PathFillRule { NonZero, EvenOdd };
enum class PathError { InvalidCommand, InvalidValue, Limit };
enum class StrokeCap { Butt, Round, Square };
enum class StrokeJoin { Miter, Round, Bevel };

struct PathStroke {
    Scalar width{1};
    StrokeCap cap{StrokeCap::Butt};
    StrokeJoin join{StrokeJoin::Miter};
    Scalar miter_limit{4};

    auto valid() const -> bool {
        return finite(width) && width >= 0 && finite(miter_limit) && miter_limit >= 1 &&
               (cap == StrokeCap::Butt || cap == StrokeCap::Round || cap == StrokeCap::Square) &&
               (join == StrokeJoin::Miter || join == StrokeJoin::Round || join == StrokeJoin::Bevel);
    }
    auto bounds(Rect path_bounds) const -> Rect {
        constexpr Scalar square_extent = 1.4142135623730951;
        const auto cap_extent = cap == StrokeCap::Square ? square_extent : 1;
        const auto extent = join == StrokeJoin::Miter ? rstd::cmp::max(miter_limit, cap_extent) : cap_extent;
        const auto spread = (width / 2) * extent;
        return {path_bounds.x - spread, path_bounds.y - spread, path_bounds.width + 2 * spread,
                path_bounds.height + 2 * spread};
    }
};

class Path {
    struct Data {
        Vec<PathCommand> commands;
        Rect bounds;
    };
    rstd::sync::Arc<Data> data_;

    explicit Path(rstd::sync::Arc<Data> data) : data_(rstd::move(data)) {}

  public:
    static constexpr Index max_commands = 4096;

    Path(const Path &other) : data_(other.data_.clone()) {}
    auto operator=(const Path &other) -> Path & {
        if (this != &other)
            data_ = other.data_.clone();
        return *this;
    }
    Path(Path &&) = default;
    auto operator=(Path &&) -> Path & = default;
    static auto create(slice<PathCommand> commands) -> Result<Path, PathError>;
    auto commands() const -> slice<PathCommand> { return data_->commands.as_slice(); }
    auto bounds() const -> Rect { return data_->bounds; }
    auto operator==(const Path &other) const -> bool {
        return rstd::sync::Arc<Data>::ptr_eq(data_, other.data_) || commands() == other.commands();
    }
};
} // namespace vui
