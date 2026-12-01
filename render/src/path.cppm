module vui.render:path;
import :renderer;

using namespace rstd::prelude;

namespace vui::gpu::detail {
struct PathEdge {
    float start_x, start_y, end_x, end_y;
};
static_assert(sizeof(PathEdge) == 16);

auto append_path_edges(Vec<PathEdge> &edges, const Path &path, Transform to_pixels, Option<PathStroke> stroke)
    -> Result<empty, Error>;

struct PathClipProgram {
    Index first{}, count{}, work{};
    FrameClipBounds bounds;
    bool empty{};
};
auto append_path_clip(Vec<PathEdge> &edges, const PathClip &path, Transform to_world, float scale_x, float scale_y)
    -> Result<PathClipProgram, Error>;
} // namespace vui::gpu::detail
