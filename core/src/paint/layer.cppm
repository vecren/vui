export module vui:paint.layer;
export import :paint.effect;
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
                        Merge,
                        Shader };
enum class FilterComposite { Over,
                             In,
                             Out,
                             Atop,
                             Xor,
                             Arithmetic };

enum class FilterPrecision { Default,
                             Float16 };

struct FilterShader {
    EffectProgram program;
    EffectParams params;
    EffectInputs inputs;
    EffectScale scale { EffectScale::Full };
};

// Keep ordinary filter steps small and copyable. Shader bindings are immutable.
class FilterShaderBinding {
    Option<rstd::sync::Arc<FilterShader>> data_;

  public:
    FilterShaderBinding() = default;
    FilterShaderBinding(FilterShader shader);
    FilterShaderBinding(Option<FilterShader> shader);
    FilterShaderBinding(const FilterShaderBinding &other);
    FilterShaderBinding(FilterShaderBinding &&) = default;
    auto operator=(const FilterShaderBinding &other) -> FilterShaderBinding &;
    auto operator=(FilterShaderBinding &&) -> FilterShaderBinding & = default;
    explicit operator bool() const { return data_ && bool(*data_); }
    auto operator*() const -> const FilterShader & { return **data_; }
    auto operator->() const -> const FilterShader * { return &**data_; }
};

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
    FilterShaderBinding shader {};
};

class LayerFilter {
    struct Data {
        MemoryVector<FilterStep> steps;
        FilterPrecision precision;
        bool has_shader;
    };
    rstd::sync::Arc<Data> data_;
    explicit LayerFilter(rstd::sync::Arc<Data> data) : data_(rstd::move(data)) {}

  public:
    // WebGPU uses fixed storage. The Vulkan render graph sizes its inputs dynamically.
    static constexpr Index max_steps = 32;
    static auto create(slice<FilterStep> steps, FilterPrecision precision = FilterPrecision::Default)
        -> Result<LayerFilter, UiError>;

    LayerFilter(const LayerFilter &other) : data_(other.data_.clone()) {}
    auto operator=(const LayerFilter &other) -> LayerFilter & {
        if (this != &other)
            data_ = other.data_.clone();
        return *this;
    }
    LayerFilter(LayerFilter &&) = default;
    auto operator=(LayerFilter &&) -> LayerFilter & = default;

    auto steps() const -> slice<FilterStep> { return data_->steps.as_slice(); }
    auto precision() const -> FilterPrecision { return data_->precision; }
    auto has_shader() const -> bool { return data_->has_shader; }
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
