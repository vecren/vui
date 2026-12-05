module vui.render:path;
import :renderer;

using namespace rstd::prelude;

namespace vui::gpu::detail {
struct PathEdge {
    float start_x, start_y, end_x, end_y;
};
static_assert(sizeof(PathEdge) == 16);
} // namespace vui::gpu::detail

namespace rstd {
template <>
struct Impl<Copy, vui::gpu::detail::PathEdge> {};
} // namespace rstd

namespace vui::gpu::detail {
struct PathGeometry {
    usize count {};
    FrameClipBounds bounds;
};

struct PreparedPath {
    PathGeometry geometry;
    Index tile {};
    bool edges_reused {}, tiles_reused {};
};

class PathCache {
    struct Raster {
        PixelSize extent;
        Serial generation;
        Scalar dpr;
        float x, y;
        friend auto operator==(const Raster &, const Raster &) -> bool = default;
    };
    struct Entry {
        Path path;
        Option<PathStroke> stroke;
        Transform to_pixels;
        Option<PathGeometry> prepared;
        Vec<PathEdge> edges;
        Vec<PathEdge> tiles[2];
        usize bytes;
        bool used;

        auto tile_words() const -> usize { return tiles[0].len() + tiles[1].len(); }
    };
    Raster raster_ {};
    rstd::collections::HashMap<const PathCommand *, Entry> entries_;
    usize bytes_ {};
    usize tile_words_ {};
    usize frame_cached_edges_ {};

  public:
    void clear();
    void begin_frame(const SurfaceInfo &surface, PixelSize extent, float raster_x, float raster_y);
    // Draws share the frame edge vector already populated by clips.
    auto append(Vec<PathEdge> &edges, Vec<PathEdge> &words, const Path &path, Transform to_pixels,
                const Option<PathStroke> &stroke, bool even_odd, usize max_words) -> Result<PreparedPath, Error>;
    auto tile_bytes() const -> usize { return tile_words_ * usize(sizeof(PathEdge)); }
};

struct PathClipProgram {
    Index first {}, count {};
    FrameClipBounds bounds;
    bool empty {};
};
auto append_path_clip(Vec<PathEdge> &edges, Vec<PathEdge> &words, const PathClip &path, Transform to_world,
                      float scale_x, float scale_y, PixelSize extent, usize max_words)
    -> Result<PathClipProgram, Error>;
} // namespace vui::gpu::detail
