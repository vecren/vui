export module vui.compose:modifier.value;
import :types;
import :inputs;
import vui;
import :modifier.element;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
struct ContentSizeAnimation;

using sizing::Auto;
using sizing::Axis;
using sizing::Fill;
using sizing::MaxContent;
using sizing::Preferred;
using sizing::SizeSpec;

// An outer-to-inner chain of declarations. Each host creates its own nodes.
class Modifier {
    Rc<MemoryVector<BehaviorDeclaration>> declarations_;
    friend class Element;

    auto writable() -> MemoryVector<BehaviorDeclaration> &;
    auto elements() const -> slice<BehaviorDeclaration> {
        return declarations_ ? declarations_->as_slice() : slice<BehaviorDeclaration> {};
    }

  public:
    auto is_empty() const -> bool { return elements().is_empty(); }
    auto clone() const -> Modifier { return *this; }
    auto eq(const Modifier &other) const noexcept -> bool;
    auto operator==(const Modifier &other) const noexcept -> bool { return eq(other); }
    auto ne(const Modifier &other) const noexcept -> bool { return !eq(other); }

    auto then(const Modifier &other) const & -> Modifier;
    auto then(const Modifier &other) && -> Modifier;
    auto then(BehaviorDeclaration value) const & -> Modifier;
    auto then(BehaviorDeclaration value) && -> Modifier;

    template <rstd::Impled<ModifierNodeElement> T>
    auto then(T value) const & -> Modifier { return then(BehaviorDeclaration(rstd::move(value))); }
    template <rstd::Impled<ModifierNodeElement> T>
    auto then(T value) && -> Modifier { return rstd::move(*this).then(BehaviorDeclaration(rstd::move(value))); }

    auto width(Axis value) const & -> Modifier { return clone().width(value); }
    auto width(Axis value) && -> Modifier { return rstd::move(*this).size(SizeSpec { .width = value }); }
    auto width(Preferred value) const & -> Modifier { return clone().width(value); }
    auto width(Preferred value) && -> Modifier { return rstd::move(*this).width(Axis { .prefer = value }); }
    auto height(Axis value) const & -> Modifier { return clone().height(value); }
    auto height(Axis value) && -> Modifier { return rstd::move(*this).size(SizeSpec { .height = value }); }
    auto height(Preferred value) const & -> Modifier { return clone().height(value); }
    auto height(Preferred value) && -> Modifier { return rstd::move(*this).height(Axis { .prefer = value }); }
    auto size(SizeSpec value) const & -> Modifier { return clone().size(value); }
    auto size(SizeSpec value) && -> Modifier;
    auto size(Size value) const & -> Modifier;
    auto size(Size value) && -> Modifier;
    auto size(Scalar width, Scalar height) const & -> Modifier { return size(Size { width, height }); }
    auto size(Scalar width, Scalar height) && -> Modifier { return rstd::move(*this).size(Size { width, height }); }
    auto padding(Scalar amount) const & -> Modifier;
    auto padding(Scalar amount) && -> Modifier;
    auto padding(Insets insets) const & -> Modifier;
    auto padding(Insets insets) && -> Modifier;
    auto padding(PaddingValues values) const & -> Modifier;
    auto padding(PaddingValues values) && -> Modifier;
    // Window edges overlap. Applied padding advances the consumed distance.
    auto consume_window_insets(Insets insets) const & -> Modifier;
    auto consume_window_insets(Insets insets) && -> Modifier;
    auto consume_window_insets(PaddingValues padding) const & -> Modifier;
    auto consume_window_insets(PaddingValues padding) && -> Modifier;
    auto animate_content_size(ContentSizeAnimation animation) const & -> Modifier;
    auto animate_content_size(ContentSizeAnimation animation) && -> Modifier;
    auto animate_content_size() const & -> Modifier;
    auto animate_content_size() && -> Modifier;
    auto background(Color color, Scalar radius = 0) const & -> Modifier;
    auto background(Color color, Scalar radius = 0) && -> Modifier;
    auto clip(Scalar radius = 0) const & -> Modifier;
    auto clip(Scalar radius = 0) && -> Modifier;
    // Explicit shapes use this modifier's local coordinates.
    auto clip(Shape shape) const & -> Modifier;
    auto clip(Shape shape) && -> Modifier;
};
template <>
struct ParameterEquality<Modifier> {
    static constexpr bool comparable = true;
    static auto equal(const Modifier &a, const Modifier &b) -> bool { return a.eq(b); }
};
} // namespace vui::compose
