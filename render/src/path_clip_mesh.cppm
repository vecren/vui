module vui.render:path_clip_mesh;
import :renderer;
import :path_mesh;

using namespace rstd::prelude;

namespace vui::gpu::detail {
// Vertices and bounds are in absolute pixels. None means no PathClip; an empty mesh means no coverage.
auto make_path_clip_mesh(slice<ClipInstance> clips, Index index, float scale_x, float scale_y, usize max_vertices)
    -> Result<Option<PathMesh>, Error>;
} // namespace vui::gpu::detail
