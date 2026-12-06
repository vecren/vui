export module vui:paint.path;
import :types;
import :memory;

using namespace rstd::prelude;

export namespace vui {
enum class PathVerb { Move,
                      Line,
                      Quadratic,
                      Cubic,
                      Close };
struct PathCommand {
    PathVerb verb {};
    Point end {}, control1 {}, control2 {};
    friend auto operator==(const PathCommand &, const PathCommand &) -> bool = default;
};
enum class PathFillRule { NonZero,
                          EvenOdd };
enum class PathError { InvalidCommand,
                       InvalidValue,
                       Limit };
enum class StrokeCap { Butt,
                       Round,
                       Square };
enum class StrokeJoin { Miter,
                        Round,
                        Bevel };

struct StrokeDashValue {
    Scalar length {};
    // Viewport-relative lengths can bypass the path's author length calibration.
    bool calibrate { true };
};

class StrokeDash {
    struct Data {
        MemoryVector<StrokeDashValue> intervals;
        StrokeDashValue offset;
    };
    rstd::sync::Arc<Data> data_;
    explicit StrokeDash(rstd::sync::Arc<Data> data) : data_(rstd::move(data)) {}

  public:
    static constexpr Index max_intervals = 256;

    StrokeDash(const StrokeDash &other) : data_(other.data_.clone()) {}
    auto operator=(const StrokeDash &other) -> StrokeDash &;
    StrokeDash(StrokeDash &&) = default;
    auto operator=(StrokeDash &&) -> StrokeDash & = default;

    static auto create(slice<Scalar> intervals, Scalar offset = 0) -> Result<StrokeDash, PathError>;
    static auto create(slice<StrokeDashValue> intervals, StrokeDashValue offset = {}) -> Result<StrokeDash, PathError>;
    auto intervals() const -> slice<StrokeDashValue> { return data_->intervals.as_slice(); }
    auto offset() const -> StrokeDashValue { return data_->offset; }
};

struct PathStroke {
    Scalar width { 1 };
    StrokeCap cap { StrokeCap::Butt };
    StrokeJoin join { StrokeJoin::Miter };
    Scalar miter_limit { 4 };
    Option<StrokeDash> dashes;
    Option<Scalar> path_length;
    bool non_scaling {};

    auto clone() const -> PathStroke;
    auto valid() const -> bool {
        return finite(width) && width >= 0 && finite(miter_limit) && miter_limit >= 1 &&
               (!path_length || (finite(*path_length) && *path_length >= 0)) &&
               (cap == StrokeCap::Butt || cap == StrokeCap::Round || cap == StrokeCap::Square) &&
               (join == StrokeJoin::Miter || join == StrokeJoin::Round || join == StrokeJoin::Bevel);
    }
    auto bounds(Rect path_bounds, Transform to_world = {}) const -> Rect;
};

class Path {
    struct Data {
        MemoryVector<PathCommand> commands;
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
