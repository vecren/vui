export module vui.compose.window_caption;
import vui.compose;

using namespace rstd::prelude;

export namespace vui::compose {
enum class WindowCaptionAction { Minimize, Maximize, Restore, Close };

struct WindowCaptionButton {
    WindowCaptionAction action;
    Action<void()> activate;
    Option<NodeRef> reference;
    bool enabled{true};
};

struct WindowCaptionControls {
    NodeRef drag_region, buttons_region;
    rstd::rc::Rc<const Vec<WindowCaptionButton>> buttons;
};
} // namespace vui::compose
