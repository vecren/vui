module vui.render:vulkan.path_mesh;
import :vulkan.renderer;
import :common.memory;

using namespace rstd::prelude;

namespace vui::gpu::detail {
struct PathVertex {
    float x, y;
};
static_assert(sizeof(PathVertex) == 2 * sizeof(float));

struct PathMesh {
    MemoryVector<PathVertex> vertices = frame_vector<PathVertex>();
    FrameClipBounds bounds;
    bool convex {};
};

// The triangle list and bounds are in pixels relative to the draw translation.
auto make_path_mesh(const Path &, Transform linear_to_pixels, const Option<PathStroke> &, Scalar raster_x,
                    Scalar raster_y) -> Result<PathMesh, Error>;
} // namespace vui::gpu::detail

namespace rstd {
template <>
struct Impl<Copy, vui::gpu::detail::PathVertex> {};
} // namespace rstd
