export module vui.compose.window_caption;
import vui.compose;

using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
enum class WindowCaptionAction { Minimize,
                                 Maximize,
                                 Restore,
                                 Close };

struct WindowCaptionButton {
    WindowCaptionAction action;
    Action<void()> activate;
    Option<NodeRef> reference;
    bool enabled { true };
};

struct WindowCaptionControls {
    NodeRef drag_region, buttons_region;
    Rc<const Vec<WindowCaptionButton>> buttons;
    NodeRef center_region;
};
} // namespace vui::compose
