export module vui.path_geometry;
import vui;

using namespace rstd::prelude;

export namespace vui::path_geometry {
struct Edge {
    float start_x, start_y, end_x, end_y;
};
struct Geometry {
    Vec<Edge> edges;
    FrameClipBounds bounds;
};
struct Error {
    ref<str> limit;
    Scalar actual, maximum;
};

class PathMeasure {
    struct Data;
    Box<Data> data_;
    explicit PathMeasure(Box<Data>);

  public:
    PathMeasure(PathMeasure &&);
    auto operator=(PathMeasure &&) -> PathMeasure &;
    ~PathMeasure();
    static auto create(const Path &) -> Result<PathMeasure, Error>;
    auto length() const -> Scalar;
    auto point_at_length(Scalar distance) const -> Option<Point>;
};

// Returns closed, oriented edge chains in pixel space, including horizontal edges.
// Non-scaling strokes use positive raster scales to recover the logical stroke space.
auto flatten(const Path &, Transform to_pixels, const Option<PathStroke> &stroke, Scalar raster_x = 1, Scalar raster_y = 1)
    -> Result<Geometry, Error>;
} // namespace vui::path_geometry
