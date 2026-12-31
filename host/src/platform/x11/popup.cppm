module vui.host:platform.x11.popup;
import :platform.linux.menu;
import :platform.x11.ffi.xlib;
import vui;
import rstd;

namespace vui::host::detail {
struct X11Popup {
    LinuxMenu menu;
    ffi::Window window {};
    Serial request {};
};
}
