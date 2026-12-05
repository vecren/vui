module vui.compose;
import :focus;
import :element;
import :behavior;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;
using rstd::rc::Weak;

namespace vui::compose {
namespace {
auto effect_error(InputError cause) -> ComposeError {
    auto error = ComposeError(ComposeStage::Effect);
    error.input = Some(InputError(cause));
    return error;
}

auto composition_alive(const Weak<ComposeSignal> &signal) -> bool {
    const auto owner = signal.upgrade();
    return owner && !owner->get()->closed;
}

auto route_action(FocusRouteAction route) -> Rc<ElementFocusRoute> {
    return rstd::rc::make_rc<ElementFocusRoute>(ElementFocusRoute {
        Box<FocusRoute>::make([route = rstd::move(route)](const FocusRouteRequest &request) {
            return route(request);
        }) });
}

struct FocusPolicyBehavior {
    struct Node {
        Option<FocusProperties> properties;
        Rc<ElementFocusRoute> route, restore_route;

        auto attach(BehaviorContext &context, Weak<Node>) -> ComposeResult<EffectLease> {
            return Ok(EffectLease([&session = context.session(), target = context.target()] {
                (void)session.input().clear_focus_properties(target);
            }));
        }
    };
    FocusProperties properties;
    Rc<ElementFocusRoute> route, restore_route;

    auto create() const -> ComposeResult<Node> { return Ok(Node {}); }
    auto update(Node &state, BehaviorContext &context) const -> ComposeResult<ModifierChange> {
        if (state.properties && *state.properties == properties && state.route.get() == route.get() &&
            state.restore_route.get() == restore_route.get())
            return Ok(ModifierChange::None);
        Option<Box<FocusRoute>> dispatch;
        if (route || restore_route) {
            dispatch = Some(Box<FocusRoute>::make([route = route, restore = restore_route, signal = context.signal()](
                                                      const FocusRouteRequest &request) {
                if (!composition_alive(signal))
                    return FocusDestination {};
                if (request.phase == FocusRoutePhase::Restore && restore)
                    return (*restore->callback)(request);
                return route ? (*route->callback)(request) : FocusDestination {};
            }));
        }
        auto applied = context.session().input().set_focus_properties(context.target(), properties, rstd::move(dispatch));
        if (applied.is_err())
            return Err(effect_error(applied.unwrap_err()));
        state.properties = Some(FocusProperties(properties));
        state.route = route;
        state.restore_route = restore_route;
        return Ok(ModifierChange::None);
    }
};

struct FocusChangedBehavior {
    struct Node {
        FocusChangedAction changed;

        void notify(const FocusState &value) {
            auto callback = changed;
            callback(value);
        }

        auto attach(BehaviorContext &context, Weak<Node> weak) -> ComposeResult<EffectLease> {
            auto &input = context.session().input();
            auto binding = input.on_focus_changed(context.target(), [weak, signal = context.signal()](const FocusState &value) {
                if (!composition_alive(signal))
                    return;
                if (auto state = weak.upgrade())
                    state->get()->notify(value);
            });
            if (binding.is_err())
                return Err(effect_error(binding.unwrap_err()));
            notify(input.focus_state(context.target()));
            return Ok(EffectLease([binding = binding.unwrap()]() mutable {
                binding.disconnect();
            }));
        }
    };
    FocusChangedAction changed;

    auto create() const -> ComposeResult<Node> { return Ok(Node { changed }); }
    auto update(Node &state, BehaviorContext &) const -> ComposeResult<ModifierChange> {
        state.changed = changed;
        return Ok(ModifierChange::None);
    }
};
}

struct FocusRequesterBehavior {
    using Attachment = FocusRequester::Attachment;
    struct Node {
        FocusRequester requester;
        Rc<Attachment> entry;

        auto attach(BehaviorContext &, Weak<Node> weak) -> ComposeResult<EffectLease> {
            return Ok(EffectLease([weak] {
                if (auto state = weak.upgrade()) {
                    if (state->get()->entry)
                        state->get()->entry.get()->lifetime.disconnect();
                    state->get()->entry = {};
                }
            }));
        }
    };
    FocusRequester requester;

    auto create() const -> ComposeResult<Node> { return Ok(Node { requester, {} }); }
    auto update(Node &state, BehaviorContext &context) const -> ComposeResult<ModifierChange> {
        if (!requester.targets_)
            return Err(effect_error(InputError::Unavailable));
        auto mount = context.document().mount_state(context.target());
        if (mount.is_err())
            return Err(ComposeError(ComposeStage::Effect, Some(mount.unwrap_err())));
        if (state.entry && state.entry->mount == mount->generation && requester.same_instance(state.requester))
            return Ok(ModifierChange::None);
        if (state.entry)
            state.entry.get()->lifetime.disconnect();
        state.requester = requester;
        auto &targets = state.requester.targets_.get()->entries;
        targets.retain([](const auto &entry) {
            return !entry.expired();
        });
        auto binding = context.document().bindings().make([signal = context.signal()] {
            return composition_alive(signal);
        });
        if (!binding.alive())
            return Err(effect_error(InputError::Unavailable));
        state.entry = rstd::rc::make_rc<Attachment>(Attachment {
            context.session(),
            context.target(),
            mount->generation,
            rstd::move(binding) });
        targets.push(state.entry.downgrade());
        return Ok(ModifierChange::None);
    }
};

FocusRequester::FocusRequester() : targets_(rstd::rc::make_rc<Targets>()) {}

auto FocusRequester::Attachment::active() const -> bool {
    if (!lifetime.alive())
        return false;
    const auto state = session.document().mount_state(id);
    return state.is_ok() && state->mounted && state->generation == mount;
}

auto FocusRequester::target() const -> Option<UiId> {
    if (targets_)
        for (const auto &entry : targets_->entries)
            if (const auto target = entry.upgrade(); target && target->get()->active())
                return Some(UiId(target->get()->id));
    return None();
}

auto FocusRequester::destination() const -> FocusDestination {
    const auto id = target();
    return id ? FocusDestination::to(*id) : FocusDestination {};
}

auto FocusRequester::request_focus(FocusDirection direction) const -> Result<empty, InputError> {
    return invoke([direction](const Attachment &target) {
        return target.session.input().request_focus(Some(UiId(target.id)), direction);
    });
}

auto FocusRequester::request_focus_when_ready(Option<ScopeId> scope) const -> Result<FocusRequestId, InputError> {
    return invoke([scope](const Attachment &target) {
        return target.session.input().focus_when_ready(target.id, scope, target.lifetime.guard());
    });
}

auto FocusRequester::capture_focus() const -> Result<empty, InputError> {
    return invoke([](const Attachment &target) {
        return target.session.input().capture_focus(target.id);
    });
}

auto FocusRequester::free_focus() const -> Result<empty, InputError> {
    return invoke([](const Attachment &target) {
        return target.session.input().free_focus(target.id);
    });
}

auto focus_policy_behavior(const ElementFocus &declaration) -> BehaviorDeclaration {
    auto properties = declaration.properties ? *declaration.properties : FocusProperties {};
    if (declaration.target && properties.focusability == Focusability::Inherit)
        properties.focusability = *declaration.target;
    properties.group |= declaration.group || bool(declaration.restorer);
    if (declaration.restorer) {
        properties.restore = true;
        properties.fallback = *declaration.restorer;
    }
    return BehaviorDeclaration(Key { "vui.focus.policy"_str },
                               FocusPolicyBehavior { properties, declaration.route, declaration.restore_route });
}

auto focusable(Element element, Focusability mode) -> Element {
    return rstd::move(element).with_focus({ .target = Some(Focusability(mode)) });
}

auto focus_group(Element element) -> Element { return rstd::move(element).with_focus({ .group = true }); }

auto focus_properties(Element element, FocusProperties properties) -> Element {
    return rstd::move(element).with_focus({ .properties = Some(FocusProperties(properties)) });
}

auto focus_properties(Element element, FocusProperties properties, FocusRouteAction route) -> Element {
    return rstd::move(element).with_focus({ .properties = Some(FocusProperties(properties)),
                                            .route = route_action(rstd::move(route)) });
}

auto focus_restorer(Element element, FocusDestination fallback) -> Element {
    return rstd::move(element).with_focus({ .restorer = Some(FocusDestination(fallback)) });
}

auto focus_restorer(Element element, FocusRequester fallback) -> Element {
    return rstd::move(element).with_focus({ .restorer = Some(FocusDestination {}), .restore_route = route_action(FocusRouteAction([fallback = rstd::move(fallback)](const FocusRouteRequest &) {
                                                                                       return fallback.destination();
                                                                                   })) });
}

auto focus_requester(Element element, FocusRequester requester) -> Element {
    return rstd::move(element).behavior(Key { "vui.focus.requester"_str }, FocusRequesterBehavior { rstd::move(requester) });
}

auto on_focus_changed(Element element, FocusChangedAction changed) -> Element {
    return rstd::move(element).behavior(Key { "vui.focus.changed"_str }, FocusChangedBehavior { rstd::move(changed) });
}
}
