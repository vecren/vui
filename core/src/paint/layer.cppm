export module vui:paint.layer;
import :types;
import :memory;

using namespace rstd::prelude;

export namespace vui {
struct GraphicsLayerProperties {
    Transform transform;
    Scalar opacity { 1 };
    Clip clip;

    auto valid() const -> bool {
        return transform.is_invertible() && finite(opacity) && opacity >= 0 && opacity <= 1 && clip.valid();
    }
    auto operator==(const GraphicsLayerProperties &) const -> bool = default;
};

enum class LayerBlend {
    Normal,
    Multiply,
    Screen,
    Overlay,
    Darken,
    Lighten,
    ColorDodge,
    ColorBurn,
    HardLight,
    SoftLight,
    Difference,
    Exclusion,
    Hue,
    Saturation,
    Color,
    Luminosity,
    PlusLighter,
};
enum class MaskMode { None,
                      Alpha,
                      Luminance };
enum class LayerColorSpace { LinearRgb,
                             Srgb };
struct BackdropBlurOptions {
    Scalar opacity { 1 };
    bool mirror {};
    LayerColorSpace color_space { LayerColorSpace::LinearRgb };
};
enum class FilterKind { Blur,
                        Offset,
                        ColorMatrix,
                        Flood,
                        Composite,
                        Blend,
                        Merge };
enum class FilterComposite { Over,
                             In,
                             Out,
                             Atop,
                             Xor,
                             Arithmetic };

// Inputs 0 and 1 are the source color and its alpha. Step results start at 2.
struct FilterStep {
    FilterKind kind;
    Index input {}, input2 {};
    Scalar x {}, y {};
    Color color {};
    float matrix[20] {};
    float arithmetic[4] {};
    LayerBlend blend { LayerBlend::Normal };
    FilterComposite composite { FilterComposite::Over };
    Option<Rect> region;
    bool srgb {};
};

class LayerFilter {
    using Steps = MemoryVector<FilterStep>;
    rstd::sync::Arc<Steps> steps_;
    explicit LayerFilter(rstd::sync::Arc<Steps> steps) : steps_(rstd::move(steps)) {}

  public:
    static constexpr Index max_steps = 32;
    static auto create(slice<FilterStep> steps) -> Result<LayerFilter, UiError>;

    LayerFilter(const LayerFilter &other) : steps_(other.steps_.clone()) {}
    auto operator=(const LayerFilter &other) -> LayerFilter & {
        if (this != &other)
            steps_ = other.steps_.clone();
        return *this;
    }
    LayerFilter(LayerFilter &&) = default;
    auto operator=(LayerFilter &&) -> LayerFilter & = default;

    auto steps() const -> slice<FilterStep> { return steps_->as_slice(); }
};

struct LayerPaint {
    Scalar opacity { 1 };
    LayerBlend blend { LayerBlend::Normal };
    MaskMode mask { MaskMode::None };
    Option<LayerFilter> filter;
    Option<Rect> region;
    Transform effect_transform;
    LayerColorSpace blend_space { LayerColorSpace::LinearRgb };
    LayerColorSpace mask_space { LayerColorSpace::Srgb };

    auto valid() const -> bool;
    auto clone() const -> LayerPaint;
};
} // namespace vui
