export module vui.compose:behavior;
import :types;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
enum class ModifierChange { None,
                            Draw,
                            Layout };

class BehaviorContext {
    UiSession &session_;
    UiId target_;
    NodeStateKey role_;
    rstd::rc::Weak<ComposeSignal> signal_;

  public:
    BehaviorContext(UiSession &session, UiId target, NodeStateKey role, rstd::rc::Weak<ComposeSignal> signal = {})
        : session_(session), target_(target), role_(role), signal_(rstd::move(signal)) {}
    auto session() -> UiSession & { return session_; }
    auto document() -> UiDocument & { return session_.document(); }
    auto target() const -> UiId { return target_; }
    auto role() const -> NodeStateKey { return role_; }
    auto signal() const -> rstd::rc::Weak<ComposeSignal> { return signal_; }
};

struct ModifierNodeElement;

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
        auto update(Node &node, BehaviorContext &context) const -> ComposeResult<ModifierChange> {
            return rstd::trait_call<1>(this, node, context);
        }
    };

    template <class T>
    using Funcs = rstd::TraitFuncs<&T::create, &T::update>;
};

struct ModifierNodeLifecycle {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = ModifierNodeLifecycle;
        auto attach(BehaviorContext &context, rstd::rc::Weak<Self> receiver) -> ComposeResult<EffectLease> {
            return rstd::trait_call<0>(this, context, rstd::move(receiver));
        }
    };

    template <class T>
    using Funcs = rstd::TraitFuncs<&T::attach>;
};
} // namespace vui::compose

export namespace rstd {
template <class Node>
    requires requires(Node &node, vui::compose::BehaviorContext &context, rc::Weak<Node> receiver) {
        { node.attach(context, rstd::move(receiver)) } -> mtp::same_as<vui::compose::ComposeResult<vui::compose::EffectLease>>;
    }
struct Impl<vui::compose::ModifierNodeLifecycle, Node> : ImplBase<Node> {
    auto attach(vui::compose::BehaviorContext &context, rc::Weak<Node> receiver)
        -> vui::compose::ComposeResult<vui::compose::EffectLease> {
        return this->self().attach(context, rstd::move(receiver));
    }
};
} // namespace rstd

export namespace vui::compose {
struct AttachedModifierNode {
    virtual ~AttachedModifierNode() = default;
    virtual auto attach(BehaviorContext &) -> ComposeResult<EffectLease> = 0;
    virtual auto input() const -> bool = 0;
    virtual auto modifier() const -> bool = 0;
    virtual auto bind_modifier(UiDocument &, UiId, NodeStateKey) -> Result<Binding, UiError> = 0;
    virtual auto prepare_input(EventRouter &, EventRouter::BehaviorEdit &, const UiDocument::PreparedEdit &, UiNodeRef,
                               NodeStateKey) -> Result<Binding, InputError> = 0;
};

template <class Node>
struct AttachedModifierNodeModel final : AttachedModifierNode {
    BindingReceiver<Node> receiver;
    explicit AttachedModifierNodeModel(Node value) : receiver(rstd::move(value)) {}

    auto attach(BehaviorContext &context) -> ComposeResult<EffectLease> override {
        if constexpr (rstd::Impled<Node, ModifierNodeLifecycle>)
            return rstd::as<ModifierNodeLifecycle>(*receiver.get()).attach(context, receiver.downgrade());
        else
            return Ok(EffectLease {});
    }
    auto input() const -> bool override { return rstd::Impled<Node, vui::Behavior>; }
    auto modifier() const -> bool override {
        return rstd::Impled<Node, vui::LayoutModifier> || rstd::Impled<Node, vui::DrawModifier>;
    }
    auto bind_modifier(UiDocument &document, UiId target, NodeStateKey role) -> Result<Binding, UiError> override {
        if constexpr (rstd::Impled<Node, vui::LayoutModifier> || rstd::Impled<Node, vui::DrawModifier>)
            return document.bind_modifier(target, receiver, role);
        else
            return Err(UiError::InvalidValue);
    }
    auto prepare_input(EventRouter &input, EventRouter::BehaviorEdit &edit, const UiDocument::PreparedEdit &document,
                       UiNodeRef target, NodeStateKey role) -> Result<Binding, InputError> override {
        if constexpr (rstd::Impled<Node, vui::Behavior>)
            return input.prepare_bind_behavior(edit, document, target, receiver.downgrade(), InputDelivery::EverySample, role);
        else
            return Err(InputError::InvalidSequence);
    }
};

struct ErasedModifierNodeElement {
    virtual ~ErasedModifierNodeElement() = default;
    virtual auto type() const -> rstd::any::TypeId = 0;
    virtual auto equivalent(const ErasedModifierNodeElement &) const -> bool = 0;
    virtual auto create() const -> ComposeResult<Rc<AttachedModifierNode>> = 0;
    virtual auto validate(const AttachedModifierNode &) const -> ComposeResult<empty> = 0;
    virtual auto update(AttachedModifierNode &, BehaviorContext &) const -> ComposeResult<ModifierChange> = 0;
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
        return Ok(Rc<AttachedModifierNode>(new AttachedModifierNodeModel<Node>(created.unwrap())));
    }
    auto validate(const AttachedModifierNode &node) const -> ComposeResult<empty> override {
        const auto &receiver = *static_cast<const AttachedModifierNodeModel<Node> &>(node).receiver.get();
        if constexpr (requires { rstd::as<ModifierNodeElement>(value).validate(receiver); })
            return rstd::as<ModifierNodeElement>(value).validate(receiver);
        else
            return Ok(empty {});
    }
    auto update(AttachedModifierNode &node, BehaviorContext &context) const -> ComposeResult<ModifierChange> override {
        auto &receiver = *static_cast<AttachedModifierNodeModel<Node> &>(node).receiver.get();
        return rstd::as<ModifierNodeElement>(value).update(receiver, context);
    }
};

struct BehaviorDeclaration {
    Key key;
    Rc<ErasedModifierNodeElement> element;
    template <rstd::Impled<ModifierNodeElement> T>
    BehaviorDeclaration(Key name, T value)
        : key(rstd::move(name)), element(Rc<ErasedModifierNodeElement>(new ModifierNodeElementModel<T>(rstd::move(value)))) {}
    BehaviorDeclaration(const BehaviorDeclaration &other) : key(other.key), element(other.element) {}
    BehaviorDeclaration(BehaviorDeclaration &&) = default;
    auto operator=(BehaviorDeclaration other) -> BehaviorDeclaration & {
        key = rstd::move(other.key);
        element = rstd::move(other.element);
        return *this;
    }
};
} // namespace vui::compose
