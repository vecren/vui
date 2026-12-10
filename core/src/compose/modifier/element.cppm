export module vui.compose:modifier.element;
import :types;
import vui;
import :modifier.node;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
struct ModifierNodeElement;
class ModifierDelegates;

namespace detail {
template <class T>
auto modifier_node_type(int) -> decltype(rstd::mtp::type_c<typename rstd::Impl<ModifierNodeElement, T>::Node>);
template <class T>
auto modifier_node_type(long) -> decltype(rstd::mtp::type_c<typename T::Node>);
template <class T>
using ModifierNodeFor = typename decltype(modifier_node_type<T>(0))::type;
}

struct ModifierNodeElement {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = ModifierNodeElement;
        using Node = detail::ModifierNodeFor<Self>;

        auto create() const -> ComposeResult<Node> { return rstd::trait_call<0>(this); }
        auto update(Node &node, BehaviorContext &context) const -> ComposeResult<empty> {
            return rstd::trait_call<1>(this, node, context);
        }
    };

    template <class T>
    using Funcs = rstd::TraitFuncs<&T::create, &T::update>;
};

struct ErasedModifierNodeElement {
    virtual ~ErasedModifierNodeElement() = default;
    virtual auto type() const -> rstd::any::TypeId = 0;
    virtual auto equivalent(const ErasedModifierNodeElement &) const -> bool = 0;
    virtual auto create() const -> ComposeResult<Rc<AttachedModifierNode>> = 0;
    virtual auto validate(const AttachedModifierNode &) const -> ComposeResult<empty> = 0;
    virtual auto delegates(const AttachedModifierNode &, ModifierDelegates &) const -> ComposeResult<empty> = 0;
    virtual auto update(AttachedModifierNode &, BehaviorContext &) const -> ComposeResult<empty> = 0;
    virtual void modify_parent_data(ParentData &) const {}
};

template <rstd::Impled<ModifierNodeElement> T>
struct ModifierNodeElementModel final : ErasedModifierNodeElement {
    using Node = detail::ModifierNodeFor<T>;
    T value;
    explicit ModifierNodeElementModel(T element) : value(rstd::move(element)) {}
    auto type() const -> rstd::any::TypeId override { return rstd::any::TypeId::of<T>(); }
    auto equivalent(const ErasedModifierNodeElement &other) const -> bool override {
        if constexpr (rstd::Impled<T, rstd::cmp::PartialEq<T>>)
            return other.type() == type() && rstd::as<rstd::cmp::PartialEq<T>>(value).eq(static_cast<const ModifierNodeElementModel &>(other).value);
        else
            return false;
    }
    auto create() const -> ComposeResult<Rc<AttachedModifierNode>> override {
        auto created = rstd::as<ModifierNodeElement>(value).create();
        if (created.is_err())
            return Err(created.unwrap_err());
        return Ok(rstd::rc::make_rc_as_in<AttachedModifierNode, AttachedModifierNodeModel<Node>>(
            detail::composition_allocator(),
            created.unwrap()));
    }
    auto validate(const AttachedModifierNode &node) const -> ComposeResult<empty> override {
        const auto &receiver = *static_cast<const AttachedModifierNodeModel<Node> &>(node).receiver.get();
        if constexpr (requires { rstd::as<ModifierNodeElement>(value).validate(receiver); })
            return rstd::as<ModifierNodeElement>(value).validate(receiver);
        else
            return Ok(empty {});
    }
    auto delegates(const AttachedModifierNode &node, ModifierDelegates &children) const -> ComposeResult<empty> override {
        const auto &receiver = *static_cast<const AttachedModifierNodeModel<Node> &>(node).receiver.get();
        if constexpr (requires { rstd::as<ModifierNodeElement>(value).delegates(receiver, children); })
            return rstd::as<ModifierNodeElement>(value).delegates(receiver, children);
        else
            return Ok(empty {});
    }
    auto update(AttachedModifierNode &node, BehaviorContext &context) const -> ComposeResult<empty> override {
        auto &receiver = *static_cast<AttachedModifierNodeModel<Node> &>(node).receiver.get();
        return rstd::as<ModifierNodeElement>(value).update(receiver, context);
    }
    void modify_parent_data(ParentData &data) const override {
        if constexpr (requires { value.modify_parent_data(data); })
            value.modify_parent_data(data);
    }
};

struct BehaviorDeclaration {
    Rc<ErasedModifierNodeElement> element;
    template <class T>
        requires(!rstd::mtp::same_as<T, BehaviorDeclaration> && rstd::Impled<T, ModifierNodeElement>)
    explicit BehaviorDeclaration(T value)
        : element(rstd::rc::make_rc_as_in<ErasedModifierNodeElement, ModifierNodeElementModel<T>>(
              detail::composition_allocator(), rstd::move(value))) {}
};

// Populated during prepare by a descriptor's optional delegates(const Node &, ModifierDelegates &) hook.
class ModifierDelegates {
    MemoryVector<BehaviorDeclaration> declarations_ { detail::composition_allocator() };
    friend class ComposeBuild;

  public:
    void add(BehaviorDeclaration value) { declarations_.push(rstd::move(value)); }

    template <rstd::Impled<ModifierNodeElement> T>
    void add(T value) { add(BehaviorDeclaration(rstd::move(value))); }
};
} // namespace vui::compose
