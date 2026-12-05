module vui.compose;
import :text_links;
import :behavior;
import :element;
import :types;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::compose {
struct TextLinkState {
    struct Press {
        PointerKey pointer;
        SequenceId sequence;
        Serial link, revision, mount;
    };
    TextLinkAction activate;
    Option<Press> press;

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
        if (input.type == EventType::SemanticAction) {
            if (event.phase != RoutePhase::Target || input.semantic_action != SemanticsAction::Activate ||
                !input.semantic_text_link || context.default_prevented())
                return;
            if (const auto *view = current_view())
                for (const auto &link : view->text_links.links())
                    if (link.id == *input.semantic_text_link) {
                        complete(context, link.id);
                        break;
                    }
            return;
        }
        const PointerKey pointer{input.device, input.pointer};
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
                        Some(Press{pointer, input.sequence, *link, view->text_links_revision, view->mount_generation});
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

    void complete(EventContext &context, Serial link) const {
        context.prevent_default();
        context.stop_propagation();
        const auto callback = activate;
        callback(link);
    }
};
} // namespace vui::compose

namespace rstd {
template <> struct Impl<vui::Behavior, vui::compose::TextLinkState> : ImplBase<vui::compose::TextLinkState> {
    void handle(vui::EventContext &context, const vui::RoutedEvent &event) { self().handle(context, event); }
};
} // namespace rstd

namespace vui::compose {
namespace {
struct TextLinkBehavior {
    using State = TextLinkState;
    TextLinkAction activate;
    auto create() const -> State { return {activate, {}}; }
    void update(State &state, BehaviorContext &) const { state.activate = activate; }
};
} // namespace

auto linked_text(UiTextValue value, TextLinkAction activate, source_location source) -> Element {
    return text(rstd::move(value), source).behavior(Key{"vui.text-links"_str}, TextLinkBehavior{rstd::move(activate)});
}
} // namespace vui::compose
