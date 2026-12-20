export module vui.svg:picture;
import vui;
import vecsvg;

using namespace rstd::prelude;

export namespace vui::svg {
struct DrawOptions {
    Color current_color {};
};

struct ShapeGeometry {
    Path path;
    Transform transform;
    PathFillRule rule;
    PathStroke stroke;
};

class Picture {
    struct Paint {
        Color color;
        float opacity;
        vecsvg::PaintKind kind;
        usize gradient;
        usize pattern;

        auto base_color(Color current) const -> Color;
    };

    struct Stop {
        GradientStop value;
        bool current_color;
    };

    struct Shape {
        Path path;
        Transform transform;
        vecsvg::Rect bounds;
        Option<vecsvg::Size> user_viewport;
        Paint fill;
        PathFillRule rule;
        Paint stroke;
        PathStroke style;
        Option<usize> dash;
        vecsvg::GradientLength dash_offset;
    };

    struct Data {
        vecsvg::Document document;
        MemoryVector<Shape> shapes;
        MemoryVector<MemoryVector<Stop>> stops;
        MemoryVector<PathClip> clips;
        MemoryVector<LayerPaint> layers;

        auto brush(const Paint &, vecsvg::Rect, vecsvg::Size, Color current) const
            -> Result<Option<GradientPaint>, UiError>;
        auto stroke(const Shape &, vecsvg::Size viewport) const -> Result<PathStroke, UiError>;
        auto draw_ops(Canvas &, slice<vecsvg::DrawCommand>, vecsvg::Size viewport, Color current, Index depth,
                      Index &tiles) const -> Result<empty, UiError>;
        auto tile(Canvas &, const Paint &, const Shape &, const PathStroke *, vecsvg::Size viewport, Color current,
                  Index depth, Index &tiles) const -> Result<empty, UiError>;
    };

    rstd::sync::Arc<Data> data_;
    explicit Picture(rstd::sync::Arc<Data> data) : data_(rstd::move(data)) {}
    friend auto prepare(const vecsvg::Document &) -> Result<Picture, UiError>;
    friend auto draw(Canvas &, const Picture &, Rect, DrawOptions) -> Result<empty, UiError>;

  public:
    Picture(const Picture &other) : data_(other.data_.clone()) {}
    auto operator=(const Picture &other) -> Picture & {
        if (this != &other)
            data_ = other.data_.clone();
        return *this;
    }
    Picture(Picture &&) = default;
    auto operator=(Picture &&) -> Picture & = default;

    auto intrinsic_size() const -> Option<Size>;
    // The index follows Document::shapes(). Clipping and layer effects remain in the draw list.
    auto geometry(usize index, Rect target) const -> Result<ShapeGeometry, UiError>;
};

// CPU icon rendering supports solid fills, strokes and opacity groups.
auto rasterize_icon(const Picture &, Index extent, DrawOptions = {}) -> Result<cpu::Surface, UiError>;
auto prepare(const vecsvg::Document &document) -> Result<Picture, UiError>;
auto prepare_path(slice<vecsvg::PathCommand> commands) -> Result<Path, UiError>;
auto draw(Canvas &canvas, const Picture &picture, Rect target, DrawOptions options = {}) -> Result<empty, UiError>;
auto record(const Picture &picture, Rect target, DrawOptions options = {}) -> Result<DisplayList, UiError>;
}
