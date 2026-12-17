module vui.compose;
import :context_request;

using namespace rstd::prelude;

namespace vui::compose {
namespace {
struct ContextRequestNode {
    Action<bool(const ContextMenuRequest &)> requested;

    void handle(EventContext &context) const {
        if (auto request = context.context_menu_request(); request && requested(*request)) {
            context.retain_focus_on_pointer_press();
            context.prevent_default();
            context.stop_propagation();
        }
    }
};
}
}

namespace rstd {
template <>
struct Impl<vui::Behavior, vui::compose::ContextRequestNode> : ImplBase<vui::compose::ContextRequestNode> {
    void handle(vui::EventContext &context, const vui::RoutedEvent &) { self().handle(context); }
};
}

namespace vui::compose {
namespace {
struct ContextRequestBehavior {
    using Node = ContextRequestNode;
    Action<bool(const ContextMenuRequest &)> requested;

    auto create() const -> ComposeResult<Node> { return Ok(Node { requested }); }
    auto update(Node &node, BehaviorContext &) const -> ComposeResult<empty> {
        node.requested = requested;
        return Ok(empty {});
    }
};
}

auto on_context_menu(Element element, Action<bool(const ContextMenuRequest &)> requested) -> Element {
    return rstd::move(element).behavior(ContextRequestBehavior { rstd::move(requested) });
}
}
