export module vui:layout.protocol;
import :layout.types;
export import :layout.padding;
import :layout.parent_data;
import :text.types;
import :text.links;
using namespace rstd::prelude;

export namespace vui {
struct LayoutPlacement {
    Rect slot;
    Size local_size;
    Transform local_to_slot;
    auto valid() const -> bool { return slot.valid() && local_size.valid() && local_to_slot.valid(); }
};
class LayoutMeasureContext : public PaddingContext {
  public:
    virtual ~LayoutMeasureContext() = default;
    virtual auto node_id() const -> UiId = 0;
    virtual auto style() const -> LayoutStyle = 0;
    virtual auto parent_viewport_constraints() const -> Option<LayoutConstraints> { return None(); }
    virtual auto child_count() const -> usize = 0;
    virtual auto child_id(usize) const -> Result<UiId, UiError> = 0;
    virtual auto child_relation(usize) const -> Result<UiRelation, UiError> = 0;
    // Parent data is borrowed for the duration of the layout callback.
    virtual auto child_parent_data(usize) const -> const ParentData * { return nullptr; }
    template <class T>
    auto child_parent_data(usize index, const ParentDataKey<T> &key) const -> const T * {
        const auto *data = child_parent_data(index);
        return data ? data->get(key) : nullptr;
    }
    virtual auto measure_child(usize, LayoutConstraints) -> Result<Size, UiError> = 0;
    virtual auto measure_child_with_padding(usize, LayoutConstraints, const PaddingValues &, Insets)
        -> Result<Size, UiError> {
        return Err(UiError::InvalidValue);
    }
    // Retain a hidden child without measuring its subtree.
    virtual auto skip_hidden_child(usize) -> Result<empty, UiError> { return Err(UiError::InvalidValue); }
    virtual auto measuring_intrinsics() const -> bool { return false; }
    virtual auto intrinsic_axis() const -> Option<IntrinsicAxis> { return None(); }
    virtual auto query_child(usize, IntrinsicAxis, LayoutConstraints = {}) -> Result<Scalar, UiError> {
        return Err(UiError::InvalidValue);
    }
    // Probe the child's size with these constraints independently of its final measurement.
    virtual auto probe_child(usize, LayoutConstraints = {}) -> Result<Size, UiError> {
        return Err(UiError::InvalidValue);
    }
    virtual auto subcompose_measurements(LayoutMeasurements) -> Result<empty, UiError> {
        return Err(UiError::InvalidValue);
    }
    virtual void request_layout() = 0;
};
class LayoutArrangeContext {
  public:
    virtual ~LayoutArrangeContext() = default;
    virtual auto node_id() const -> UiId = 0;
    virtual auto style() const -> LayoutStyle = 0;
    virtual auto child_count() const -> usize = 0;
    virtual auto child_id(usize) const -> Result<UiId, UiError> = 0;
    virtual auto child_relation(usize) const -> Result<UiRelation, UiError> = 0;
    virtual auto child_parent_data(usize) const -> const ParentData * { return nullptr; }
    template <class T>
    auto child_parent_data(usize index, const ParentDataKey<T> &key) const -> const T * {
        const auto *data = child_parent_data(index);
        return data ? data->get(key) : nullptr;
    }
    virtual auto desired_child(usize) -> Result<Size, UiError> = 0;
    virtual auto child_text(usize) -> Result<TextPlacement, UiError> { return Err(UiError::InvalidValue); }
    virtual auto set_text_input_area(Option<Rect>) -> Result<empty, UiError> { return Err(UiError::InvalidValue); }
    // Regions are local to the inner layout. Reflow keeps the nonzero source revision; a new source changes it.
    virtual auto set_text_link_projection(TextLinkProjection, Serial) -> Result<empty, UiError> {
        return Err(UiError::InvalidValue);
    }
    virtual void request_paint() {}
    virtual auto arrange_child(usize, Rect) -> Result<empty, UiError> = 0;
    virtual auto skip_hidden_child(usize) -> Result<empty, UiError> { return Err(UiError::InvalidValue); }
    virtual auto place_child(usize, LayoutPlacement) -> Result<empty, UiError> { return Err(UiError::InvalidValue); }
    virtual auto set_clip(Clip) -> Result<empty, UiError> { return Err(UiError::InvalidValue); }
    virtual void request_layout() = 0;
};
class LayoutStrategy {
  public:
    virtual ~LayoutStrategy() = default;
    virtual auto measure(LayoutMeasureContext &, LayoutConstraints) -> Result<Size, UiError> = 0;
    virtual auto arrange(LayoutArrangeContext &, Size) -> Result<empty, UiError> = 0;
};
struct Layout {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = Layout;
        auto measure(LayoutMeasureContext &context, LayoutConstraints constraints) -> Result<Size, UiError> {
            return rstd::trait_call<0>(this, context, constraints);
        }
        auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
            return rstd::trait_call<1>(this, context, size);
        }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::measure, &T::arrange>;
};
} // namespace vui
