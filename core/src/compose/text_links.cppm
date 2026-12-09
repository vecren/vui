export module vui.compose:text_links;
import :callables;
import :element;
import :types;
import vui;
using namespace rstd::prelude;

export namespace vui::compose {
using TextLinkAction = Action<void(Serial)>;

auto with_text_link_action(Element element, TextLinkAction activate) -> Element;

// Link IDs identify occurrences and must change when their action target changes.
auto linked_text(UiTextValue value, TextLinkAction activate, source_location source = source_location::current())
    -> Element;
}
