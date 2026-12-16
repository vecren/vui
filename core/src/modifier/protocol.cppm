export module vui:modifier.protocol;
import :layout.protocol;
import :paint.protocol;
import :node.state;
using namespace rstd::prelude;

export namespace vui {
class ModifierMeasureContext : public PaddingContext {
  protected:
    bool fixed_width_ {}, fixed_height_ {};

  public:
    virtual ~ModifierMeasureContext() = default;
    virtual auto node_id() const -> UiId = 0;
    virtual auto role() const -> NodeStateKey = 0;
    virtual auto measuring_intrinsics() const -> bool { return false; }
    virtual auto measure_content(LayoutConstraints) -> Result<Size, UiError> = 0;
    // Explicit axes keep their measured extent when the parent stretches children.
    auto measure_sized_content(LayoutConstraints limits, Option<Scalar> width, Option<Scalar> height)
        -> Result<Size, UiError> {
        if (!limits.valid() || !Size { width.unwrap_or(0), height.unwrap_or(0) }.valid())
            return Err(UiError::InvalidValue);
        auto tighten = [](Scalar value, Scalar &minimum, Option<Scalar> &maximum) {
            minimum = rstd::cmp::max(minimum, rstd::cmp::min(value, maximum.unwrap_or(value)));
            maximum = Some(minimum);
        };
        fixed_width_ = width.is_some();
        fixed_height_ = height.is_some();
        if (width)
            tighten(*width, limits.min_width, limits.max_width);
        if (height)
            tighten(*height, limits.min_height, limits.max_height);
        return measure_content(limits);
    }
    virtual auto measure_content_consuming(LayoutConstraints, Insets) -> Result<Size, UiError> {
        return Err(UiError::InvalidValue);
    }
};
class ModifierArrangeContext {
  public:
    virtual ~ModifierArrangeContext() = default;
    virtual auto node_id() const -> UiId = 0;
    virtual auto role() const -> NodeStateKey = 0;
    virtual auto desired_content() const -> Size = 0;
    // Applies in this modifier's coordinates to the remaining content.
    virtual auto clip_content(Clip) -> Result<empty, UiError> = 0;
    virtual auto place_content(LayoutPlacement) -> Result<empty, UiError> = 0;
};
class ModifierDrawContext {
  public:
    virtual ~ModifierDrawContext() = default;
    virtual auto role() const -> NodeStateKey = 0;
    virtual auto paint() -> PaintContext & = 0;
    virtual auto draw_content() -> Result<empty, UiError> = 0;
};
struct LayoutModifier {
    // Measurement may run before attachment; mount-time services belong to arrangement or drawing.
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = LayoutModifier;
        auto measure(ModifierMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
            return rstd::trait_call<0>(this, context, constraints);
        }
        auto arrange(ModifierArrangeContext &context, Size size) -> Result<empty, UiError> {
            return rstd::trait_call<1>(this, context, size);
        }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::measure, &T::arrange>;
};
struct DrawModifier {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = DrawModifier;
        auto draw(ModifierDrawContext &context) -> Result<empty, UiError> { return rstd::trait_call<0>(this, context); }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::draw>;
};
struct ModifierGeometry {
    Size size;
    Transform local_to_node;
};
}

namespace vui {
template <class Context, class Measure>
auto measure_modifier_step(Context &context, LayoutConstraints constraints, Measure &&measure)
    -> Result<Size, UiError> {
    auto result = measure(context, constraints);
    if (context.error)
        return Err(*context.error);
    if (result.is_err())
        return result;
    auto size = result.unwrap();
    if (!context.called || !size.valid() || size.width < constraints.min_width || size.height < constraints.min_height ||
        (constraints.max_width && size.width > *constraints.max_width) ||
        (constraints.max_height && size.height > *constraints.max_height))
        return Err(UiError::InvalidValue);
    return Ok(size);
}

class ModifierReceiver {
  public:
    virtual ~ModifierReceiver() = default;
    virtual auto diagnostic_type() const -> const char * = 0;
    virtual auto layout() const -> bool = 0;
    virtual auto drawing() const -> bool = 0;
    virtual auto measure(ModifierMeasureContext &, LayoutConstraints) -> Result<Size, UiError> = 0;
    virtual auto arrange(ModifierArrangeContext &, Size) -> Result<empty, UiError> = 0;
    virtual auto draw(ModifierDrawContext &) -> Result<empty, UiError> = 0;
};
}
