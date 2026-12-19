export module vui.render:common.plan;
import vui;
import rstd;

using namespace rstd::prelude;

export namespace vui::canvas {
enum class ErrorKind { Invalid,
                       Unsupported,
                       Limit,
                       Text };
struct Error {
    ErrorKind kind;
    Index pass {}, draw {};
};

auto plan(DisplayList list, SurfaceInfo target, Color current = { 0, 0, 0, 1 }) -> Result<FramePlan, Error>;
}
