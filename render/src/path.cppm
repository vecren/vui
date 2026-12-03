module vui.render:path;
import :renderer;

using namespace rstd::prelude;

namespace vui::gpu::detail {
struct PathEdge {
    float start_x, start_y, end_x, end_y;
};
static_assert(sizeof(PathEdge) == 16);

auto append_path_edges(Vec<PathEdge> &edges, const Path &path, Transform to_pixels, const Option<PathStroke> &stroke,
                       Scalar raster_x = 1, Scalar raster_y = 1) -> Result<empty, Error>;

struct PreparedPath {
    usize count{};
    FrameClipBounds bounds;
    bool reused{};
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
        Option<PreparedPath> prepared;
        Vec<PathEdge> edges;
        usize bytes;
        bool used;
    };
    Raster raster_{};
    rstd::collections::HashMap<const PathCommand *, Entry> entries_;
    usize bytes_{};

  public:
    void clear();
    void begin_frame(const SurfaceInfo &surface, PixelSize extent, float raster_x, float raster_y);
    auto append(Vec<PathEdge> &edges, const Path &path, Transform to_pixels, const Option<PathStroke> &stroke)
        -> Result<PreparedPath, Error>;
};

struct PathClipProgram {
    Index first{}, count{};
    FrameClipBounds bounds;
    bool empty{};
};
auto append_path_clip(Vec<PathEdge> &edges, Vec<PathEdge> &words, const PathClip &path, Transform to_world,
                      float scale_x, float scale_y, PixelSize extent, usize max_words)
    -> Result<PathClipProgram, Error>;
} // namespace vui::gpu::detail
