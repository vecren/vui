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
