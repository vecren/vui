export module vui.compose:context_request;
import vui;
import :element;
import :callables;

export namespace vui::compose {
using vui::ContextMenuRequest;

// Return false to let an ancestor handle the request.
auto on_context_menu(Element element, Action<bool(const ContextMenuRequest &)> requested) -> Element;
}
