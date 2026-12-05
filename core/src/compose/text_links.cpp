module vui.compose;
import :text_links;
import :element;
import :types;
using namespace rstd::prelude;

namespace vui::compose {
struct TextLinkNode {
    struct Press {
        PointerKey pointer;
        SequenceId sequence;
        Serial link, revision, mount;
    };
    struct KeyPress {
        vui::Key key;
        Serial link, focus;
    };
    TextLinkAction activate;
    Option<Press> press;
    Option<KeyPress> key_press;

    void handle(EventContext &context, const RoutedEvent &event) {
        const auto &input = event.input;
        const auto current_view = [&]() -> const UiVisual * {
            const auto *view = context.visual(event.current);
            if (!view || !view->text_links_revision)
                return nullptr;
            const auto revision = context.document().text_links_revision(event.current);
            const auto mount = context.document().mount_state(event.current);
            return revision.is_ok() && *revision == view->text_links_revision && mount.is_ok() && mount->mounted &&
                           mount->generation == view->mount_generation
                       ? view
                       : nullptr;
        };
        if (input.type == EventType::FocusLost) {
            key_press = None();
            return;
        }
        if (input.type == EventType::KeyDown || input.type == EventType::KeyUp) {
            if (event.phase == RoutePhase::Target)
                handle_key(context, input);
            return;
        }
        const PointerKey pointer { input.device, input.pointer };
        if (input.type == EventType::PointerCancel || input.type == EventType::CaptureLost) {
            if (press && press->pointer == pointer && press->sequence == input.sequence)
                press = None();
            return;
        }
        if (event.phase != RoutePhase::Target ||
            (input.pointer_kind != PointerKind::Touch && input.button != PointerButton::Primary))
            return;
        if (input.type == EventType::PointerDown) {
            if (press || context.default_prevented())
                return;
            if (const auto *view = current_view())
                if (auto link = view->text_link_at(event.local)) {
                    // Keep the routed pointer sequence so scrolling can still win the gesture.
                    press =
                        Some(Press { pointer, input.sequence, *link, view->text_links_revision, view->mount_generation });
                    context.prevent_default();
                    context.stop_propagation();
                }
            return;
        }
        if (input.type != EventType::PointerUp || !press || press->pointer != pointer ||
            press->sequence != input.sequence)
            return;
        const auto down = press.take().unwrap();
        const auto *view = current_view();
        if (!view || view->text_links_revision != down.revision || view->mount_generation != down.mount ||
            context.default_prevented() || !context.hit_within() ||
            view->text_link_at(event.local) != Some(Serial(down.link)))
            return;
        complete(context, down.link);
    }

    void handle_key(EventContext &context, const InputEvent &input) {
        if (input.key != vui::Key::Enter && input.key != vui::Key::Space)
            return;
        auto link = context.focused_text_link();
        if (input.type == EventType::KeyDown) {
            if (!link || input.modifiers != Modifiers {} || context.default_prevented())
                return;
            if (!key_press && !input.repeat)
                key_press = Some(KeyPress { input.key, *link, context.focus_revision() });
            context.prevent_default();
            context.stop_propagation();
            return;
        }
        if (!key_press || key_press->key != input.key)
            return;
        const auto down = key_press.take().unwrap();
        if (link == Some(Serial(down.link)) && context.focus_revision() == down.focus && !context.default_prevented())
            complete(context, down.link);
    }

    void complete(EventContext &context, Serial link) const {
        if (context.activate_text_link(link)) {
            context.prevent_default();
            context.stop_propagation();
        }
    }

    auto attach(BehaviorContext &context, rstd::rc::Weak<TextLinkNode> receiver) -> ComposeResult<EffectLease> {
        auto action = Box<rstd::dyn<rstd::FnMut<bool(Serial)>>>::make(
            [receiver = rstd::move(receiver)](Serial id) {
                const auto state = receiver.upgrade();
                if (!state)
                    return false;
                const auto callback = (*state)->activate;
                callback(id);
                return true;
            });
        auto binding = context.session().input().bind_text_link_action(context.target(), rstd::move(action));
        if (binding.is_err()) {
            auto error = ComposeError(ComposeStage::Effect);
            error.input = Some(binding.unwrap_err());
            return Err(rstd::move(error));
        }
        return Ok(EffectLease([binding = binding.unwrap()]() mutable {
            binding.disconnect();
        }));
    }
};
} // namespace vui::compose

namespace rstd {
template <>
struct Impl<vui::Behavior, vui::compose::TextLinkNode> : ImplBase<vui::compose::TextLinkNode> {
    void handle(vui::EventContext &context, const vui::RoutedEvent &event) { self().handle(context, event); }
};
} // namespace rstd

namespace vui::compose {
namespace {
struct TextLinkBehavior {
    using Node = TextLinkNode;
    TextLinkAction activate;
    auto create() const -> ComposeResult<Node> { return Ok(Node { activate }); }
    auto update(Node &node, BehaviorContext &) const -> ComposeResult<empty> {
        node.activate = activate;
        return Ok(empty {});
    }
};
} // namespace

auto with_text_link_action(Element element, TextLinkAction activate) -> Element {
    return rstd::move(element).behavior(TextLinkBehavior { rstd::move(activate) });
}

auto linked_text(UiTextValue value, TextLinkAction activate, source_location source) -> Element {
    return with_text_link_action(text(rstd::move(value), source), rstd::move(activate));
}
} // namespace vui::compose
