export module vui.compose:modifier.value;
import :types;
import vui;
import :modifier.element;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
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
    auto ne(const Modifier &other) const noexcept -> bool { return !eq(other); }

    auto then(const Modifier &other) const & -> Modifier;
    auto then(const Modifier &other) && -> Modifier;
    auto then(BehaviorDeclaration value) const & -> Modifier;
    auto then(BehaviorDeclaration value) && -> Modifier;

    template <rstd::Impled<ModifierNodeElement> T>
    auto then(T value) const & -> Modifier { return then(BehaviorDeclaration(rstd::move(value))); }
    template <rstd::Impled<ModifierNodeElement> T>
    auto then(T value) && -> Modifier { return rstd::move(*this).then(BehaviorDeclaration(rstd::move(value))); }

    auto padding(Scalar amount) const & -> Modifier;
    auto padding(Scalar amount) && -> Modifier;
    auto background(Color color, Scalar radius = 0) const & -> Modifier;
    auto background(Color color, Scalar radius = 0) && -> Modifier;
    auto clip(Scalar radius = 0) const & -> Modifier;
    auto clip(Scalar radius = 0) && -> Modifier;
};
} // namespace vui::compose
