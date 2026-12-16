export module vui.compose:modifier.node;
import :environment;
import :types;
import vui;
using namespace rstd::prelude;

export namespace vui::compose {
class CompositionRuntime;

class BehaviorContext {
    UiSession &session_;
    UiId target_;
    const rstd::rc::Rc<NodeLink> &link_;
    NodeStateKey role_;
    rstd::rc::Weak<ComposeSignal> signal_;
    struct MountedLocals {
        const CompositionEnvironment &environment;
        vui::state::Graph &graph;
        Vec<ModifierLocalSource> &sources;
        bool &added;
    };
    MountedLocals *mounted_locals_ {};
    bool draw_requested_ {}, layout_requested_ {}, placement_requested_ {};
    friend class CompositionRuntime;

    auto apply_invalidation(bool automatic = false) -> Result<empty, UiError> {
        const bool layout = rstd::exchange(layout_requested_, false);
        const bool draw = rstd::exchange(draw_requested_, false);
        const bool placement = rstd::exchange(placement_requested_, false) && !layout;
        if (layout) {
            auto invalidated = document().invalidate_layout(target_);
            if (invalidated.is_err())
                return invalidated;
        }
        if (automatic) {
            auto invalidated = document().invalidate_modifier(target_, role_, placement);
            if (invalidated.is_err())
                return invalidated;
        } else if (placement) {
            auto invalidated = document().invalidate_placement(target_);
            if (invalidated.is_err())
                return invalidated;
        }
        if (draw)
            return document().invalidate_paint(target_);
        return Ok(empty {});
    }

    BehaviorContext(UiSession &session, const rstd::rc::Rc<NodeLink> &link, NodeStateKey role,
                    rstd::rc::Weak<ComposeSignal> signal)
        : session_(session), target_(link->id), link_(link), role_(role), signal_(rstd::move(signal)) {}

  public:
    auto target_ref() const -> NodeRef { return NodeRef(link_.clone()); }
    auto session() -> UiSession & { return session_; }
    auto document() -> UiDocument & { return session_.document(); }
    auto target() const -> UiId { return target_; }
    auto role() const -> NodeStateKey { return role_; }
    auto signal() const -> rstd::rc::Weak<ComposeSignal> { return signal_; }
    // Bind a read-only local for this node's attachment lifetime.
    template <class T>
    auto local(const CompositionLocal<T> &key) -> ComposeResult<ModifierLocal<T>> {
        if (!mounted_locals_)
            return Err(ComposeError(ComposeStage::Closed));
        auto &mounted = *mounted_locals_;
        auto fallback = key.fallback();
        for (const auto &entry : mounted.sources)
            if (entry.read.fallback.identity() == fallback.identity())
                return Ok(ModifierLocal<T>(entry.source.value()));
        auto value = mounted.environment.resolve(fallback);
        if (value.value_->type() != rstd::any::TypeId::of<T>())
            return Err(ComposeError(ComposeStage::Type));
        auto source = mounted.graph.cell(value.value_.clone(), [](const auto &a, const auto &b) {
            return a.get() == b.get();
        });
        if (source.is_err())
            return Err(state_error(source.unwrap_err()));
        auto cell = source.unwrap();
        auto reader = ModifierLocal<T>(cell.value());
        mounted.sources.push({ { rstd::move(fallback), rstd::move(value) }, rstd::move(cell) });
        mounted.added = true;
        return Ok(rstd::move(reader));
    }
    // The receiver declares observes_layout. Deliver coordinates from a completed publication.
    auto on_layout_changed(auto callback) -> Result<Binding, UiError> {
        return document().on_modifier_layout_changed(target_, role_, rstd::move(callback));
    }
    // Requests are applied after a successful update or attach.
    void invalidate_draw() { draw_requested_ = true; }
    void invalidate_layout() { layout_requested_ = true; }
    void invalidate_placement() { placement_requested_ = true; }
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
    virtual auto layout() const -> bool = 0;
    virtual auto measure(ModifierMeasureContext &, LayoutConstraints) -> Result<Size, UiError> = 0;
    virtual auto modifier(bool delegated) const -> bool = 0;
    virtual void enable_delegate_input() = 0;
    virtual auto should_auto_invalidate() const -> bool = 0;
    virtual auto bind_modifier(UiDocument &, UiId, NodeStateKey, bool delegated) -> Result<Binding, UiError> = 0;
    virtual auto prepare_input(EventRouter &, EventRouter::BehaviorEdit &, const UiDocument::PreparedEdit &, UiNodeRef,
                               NodeStateKey, bool delegated) -> Result<Binding, InputError> = 0;
};

template <class Node>
struct AttachedModifierNodeModel final : AttachedModifierNode {
    struct DelegateInputReceiver {
        rstd::rc::Weak<Node> node;
        bool enabled {};

        void handle(EventContext &context, const RoutedEvent &event)
            requires rstd::Impled<Node, vui::Behavior>
        {
            if (enabled)
                if (auto receiver = node.upgrade())
                    rstd::as<vui::Behavior>(*receiver->get()).handle(context, event);
        }
    };
    BindingReceiver<Node> receiver;
    using DelegateReceiverBox = detail::CompositionBox<BindingReceiver<DelegateInputReceiver>>;
    Option<DelegateReceiverBox> delegate_input;
    explicit AttachedModifierNodeModel(Node value) : receiver(rstd::move(value), detail::composition_allocator()) {}

    static constexpr bool positioned_input = [] {
        if constexpr (rstd::Impled<Node, vui::Behavior> && requires { Node::hit_test_at_modifier; })
            return bool(Node::hit_test_at_modifier);
        return false;
    }();
    static constexpr bool observes_layout = [] {
        if constexpr (requires { Node::observes_layout; })
            return bool(Node::observes_layout);
        return false;
    }();

    auto attach(BehaviorContext &context) -> ComposeResult<EffectLease> override {
        if constexpr (rstd::Impled<Node, ModifierNodeLifecycle>)
            return rstd::as<ModifierNodeLifecycle>(*receiver.get()).attach(context, receiver.downgrade());
        else
            return Ok(EffectLease {});
    }
    auto input() const -> bool override { return rstd::Impled<Node, vui::Behavior>; }
    auto layout() const -> bool override { return rstd::Impled<Node, vui::LayoutModifier>; }
    auto measure(ModifierMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> override {
        if constexpr (rstd::Impled<Node, vui::LayoutModifier>)
            return rstd::as<vui::LayoutModifier>(*receiver.get()).measure(context, limits);
        else
            return context.measure_content(limits);
    }
    auto modifier(bool delegated) const -> bool override {
        return observes_layout || positioned_input || (delegated && input()) || layout() || rstd::Impled<Node, vui::DrawModifier>;
    }
    void enable_delegate_input() override {
        if (delegate_input)
            (*delegate_input)->get()->enabled = true;
    }
    auto should_auto_invalidate() const -> bool override {
        if constexpr (!(rstd::Impled<Node, vui::LayoutModifier> || rstd::Impled<Node, vui::DrawModifier>))
            return false;
        if constexpr (requires { Node::auto_invalidate; })
            return Node::auto_invalidate;
        return true;
    }
    auto bind_modifier(UiDocument &document, UiId target, NodeStateKey role, bool delegated)
        -> Result<Binding, UiError> override {
        if constexpr (rstd::Impled<Node, vui::Behavior>)
            if (delegated || positioned_input)
                return document.bind_positioned_modifier(target, receiver, role, observes_layout);
        if constexpr (observes_layout)
            return document.bind_observed_modifier(target, receiver, role);
        else if constexpr (rstd::Impled<Node, vui::LayoutModifier> || rstd::Impled<Node, vui::DrawModifier>)
            return document.bind_modifier(target, receiver, role);
        else
            return Err(UiError::InvalidValue);
    }
    auto prepare_input(EventRouter &input, EventRouter::BehaviorEdit &edit, const UiDocument::PreparedEdit &document,
                       UiNodeRef target, NodeStateKey role, bool delegated) -> Result<Binding, InputError> override {
        if constexpr (rstd::Impled<Node, vui::Behavior>) {
            if (delegated) {
                if (!delegate_input)
                    delegate_input = Some(DelegateReceiverBox::make_in(detail::composition_allocator(),
                                                                       DelegateInputReceiver { receiver.downgrade() },
                                                                       detail::composition_allocator()));
                return input.prepare_bind_behavior(edit, document, target, **delegate_input, InputDelivery::EverySample, role, true);
            }
            return input.prepare_bind_behavior(edit, document, target, receiver, InputDelivery::EverySample, role, positioned_input);
        }
        return Err(InputError::InvalidSequence);
    }
};
} // namespace vui::compose
