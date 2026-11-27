module vui;
import :paint.path;

using namespace rstd::prelude;
using rstd::cmp::max;
using rstd::cmp::min;

namespace vui {
auto Path::create(slice<PathCommand> commands) -> Result<Path, PathError> {
    if (commands.len() > usize(max_commands))
        return Err(PathError::Limit);
    auto valid_point = [](Point point) { return finite(point.x) && finite(point.y); };
    Point minimum{}, maximum{};
    if (!commands.is_empty())
        minimum = maximum = commands[usize()].end;
    auto include = [&](Point point) {
        minimum = {min(minimum.x, point.x), min(minimum.y, point.y)};
        maximum = {max(maximum.x, point.x), max(maximum.y, point.y)};
    };
    bool started{};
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
    const Rect bounds{minimum.x, minimum.y, maximum.x - minimum.x, maximum.y - minimum.y};
    if (!bounds.valid())
        return Err(PathError::InvalidValue);
    return Ok(Path(rstd::sync::Arc<Data>::make(Data{Vec<PathCommand>::from(commands), bounds})));
}
} // namespace vui
