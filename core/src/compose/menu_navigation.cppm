export module vui.compose:menu_navigation;
import :element;
using namespace rstd::prelude;

export namespace vui::compose {
// Arrow keys cycle through the panel's focusable descendants in document order.
auto menu_navigation(Element panel) -> Element;
// One Tab stop. Arrow keys follow the axis and Home/End select the extremes.
auto toolbar_navigation(Element panel, bool vertical = false) -> Element;
// The supplied control owns its enabled state, activation and appearance.
auto menu_item(Element control, String label) -> Element;
}
