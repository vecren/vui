export module vui.compose:split_view;
import :element;
import :runtime;
import vui.controls;
using namespace rstd::prelude;

export namespace vui::compose {
struct SplitViewOptions {
    SplitLayout layout;
    bool leading_expanded { true }, trailing_expanded { true };
    Option<SpringSpec> transition;
    PointerCursors divider_cursors;
    SplitCollapseAnchors collapse_anchors;
    SplitPaneMotion pane_motion { SplitPaneMotion::Resize };
    auto operator==(const SplitViewOptions &) const -> bool = default;
};

auto split_view(Element leading, Element trailing, Option<Element> divider, SplitViewOptions,
                source_location source = source_location::current()) -> Element;
} // namespace vui::compose
