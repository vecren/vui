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
} // namespace vui::gpu::detail
