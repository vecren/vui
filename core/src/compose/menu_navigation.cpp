module vui.compose;
import :menu_navigation;
import :focus;
using namespace rstd::prelude;

namespace vui::compose {
namespace {
template <bool Toolbar, bool Vertical>
struct GroupNavigation {
    struct Node {
        auto attach(BehaviorContext &context, rstd::rc::Weak<Node>) -> ComposeResult<EffectLease> {
            auto &input = context.session().input();
            const auto target = context.target();
            auto keys = context.document().bindings().make();
            auto registered = input.on(target, EventType::KeyDown, keys.guard(), [&input, target](EventContext &event, const RoutedEvent &key) {
                if (key.input.modifiers != Modifiers {} || event.default_prevented())
                    return;
                FocusStep step;
                switch (key.input.key) {
                case vui::Key::Home:
                    step = FocusStep::First;
                    break;
                case vui::Key::End:
                    step = FocusStep::Last;
                    break;
                case (Vertical ? vui::Key::Up : vui::Key::Left):
                    step = FocusStep::Previous;
                    break;
                case (Vertical ? vui::Key::Down : vui::Key::Right):
                    step = FocusStep::Next;
                    break;
                default:
                    return;
                }
                if (input.move_focus_within(target, step)) {
                    event.prevent_default();
                    event.stop_propagation();
                }
            },
                                       Toolbar ? RoutePhase::Bubble : RoutePhase::Capture);
            if (!registered) {
                ComposeError error(ComposeStage::Effect);
                error.input = Some(registered.unwrap_err());
                return Err(rstd::move(error));
            }
            return Ok(EffectLease([keys = rstd::move(keys)]() mutable {
                keys.disconnect();
            }));
        }
    };
    auto create() const -> ComposeResult<Node> { return Ok(Node {}); }
    auto update(Node &, BehaviorContext &) const -> ComposeResult<empty> { return Ok(empty {}); }
};

struct MenuHover {
    struct Node {};
    auto create() const -> ComposeResult<Node> { return Ok(Node {}); }
    auto update(Node &, BehaviorContext &) const -> ComposeResult<empty> { return Ok(empty {}); }
};
}
}

namespace rstd {
template <>
struct Impl<vui::Behavior, vui::compose::MenuHover::Node> : ImplBase<vui::compose::MenuHover::Node> {
    void handle(vui::EventContext &context, const vui::RoutedEvent &event) {
        if (event.input.type == vui::EventType::PointerMove && event.input.pointer_kind != vui::PointerKind::Touch)
            (void)context.focus();
    }
};
}

namespace vui::compose {
auto menu_navigation(Element panel) -> Element {
    return rstd::move(panel).behavior(GroupNavigation<false, true> {}).behavior(semantics({ .role = Some(SemanticsRole::Menu) }));
}

auto toolbar_navigation(Element panel, bool vertical) -> Element {
    auto group = focus_properties(rstd::move(panel), { .group = true, .restore = true, .single_tab_stop = true })
                     .behavior(semantics({ .role = Some(SemanticsRole::Toolbar) }));
    if (vertical)
        return rstd::move(group).behavior(GroupNavigation<true, true> {});
    return rstd::move(group).behavior(GroupNavigation<true, false> {});
}

auto menu_item(Element control, String label) -> Element {
    return rstd::move(control).behavior(MenuHover {}).behavior(semantics({ .role = Some(SemanticsRole::MenuItem), .label = Some(rstd::move(label)), .merge_descendants = true }));
}
}
