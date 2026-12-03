module vui.render:path.tiles;
import :path;
import :renderer;

using namespace rstd::prelude;

namespace vui::gpu::detail {
auto append_path_tiles(Vec<PathEdge> &words, slice<PathEdge> geometry, FrameClipBounds bounds, PixelSize extent,
                       bool even_odd, usize max_words) -> Result<Index, Error>;
} // namespace vui::gpu::detail
