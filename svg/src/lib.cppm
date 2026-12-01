export module vui.svg;
export import vui;
export import vecsvg;

using namespace rstd::prelude;

export namespace vui::svg {
struct DrawOptions {
    Color current_color{};
};

class Picture {
    struct Paint {
        Color color;
        float opacity;
        vecsvg::PaintKind kind;
        usize gradient;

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
        Option<usize> clip;
        Option<vecsvg::Size> user_viewport;
        Paint fill;
        PathFillRule rule;
        Paint stroke;
        PathStroke style;
    };

    struct Data {
        vecsvg::Document document;
        Vec<Shape> shapes;
        Vec<Vec<Stop>> stops;
        Vec<PathClip> clips;

        auto brush(const Paint &, vecsvg::Rect, vecsvg::Size, Color current) const
            -> Result<Option<GradientPaint>, UiError>;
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
};

auto prepare(const vecsvg::Document &document) -> Result<Picture, UiError>;
auto draw(Canvas &canvas, const Picture &picture, Rect target, DrawOptions options = {}) -> Result<empty, UiError>;
}
