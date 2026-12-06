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

// Returns closed, oriented edge chains in pixel space, including horizontal edges.
// Non-scaling strokes use positive raster scales to recover the logical stroke space.
auto flatten(const Path &, Transform to_pixels, const Option<PathStroke> &stroke, Scalar raster_x = 1, Scalar raster_y = 1)
    -> Result<Geometry, Error>;
} // namespace vui::path_geometry
