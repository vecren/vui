module vui.host:platform.wayland.popup;
import :desktop;
import :platform.linux.menu;
import :platform.wayland.ffi;
import :platform.wayland.shm;
import vui;
import rstd;
using namespace rstd::prelude;

namespace vui::host::detail {
class WaylandConnection;

class WaylandPopup {
    LinuxMenu menu_;
    Serial request_ {};
    ffi::wl_surface *surface_ {};
    ffi::xdg_surface *xdg_ {};
    ffi::xdg_popup *role_ {};
    bool grabbed_ {}, configured_ {}, dirty_ {};
    usize pixel_count_ {};
    struct Slot {
        WaylandArgbBuffer buffer;
        bool busy {};
    };
    Slot slots_[2];

    static void release(void *data, ffi::wl_buffer *) { static_cast<Slot *>(data)->busy = false; }
    static void configure(void *data, ffi::xdg_surface *surface, rstd::uint32_t serial);
    static void layout(void *data, ffi::xdg_popup *, rstd::int32_t, rstd::int32_t, rstd::int32_t width, rstd::int32_t height);
    static void dismiss(void *data, ffi::xdg_popup *) { static_cast<WaylandPopup *>(data)->cancel(); }
    static void repositioned(void *, ffi::xdg_popup *, rstd::uint32_t) {}
    ffi::wl_buffer_listener buffer_listener_ { release };
    ffi::xdg_surface_listener surface_listener_ { configure };
    ffi::xdg_popup_listener popup_listener_ { layout, dismiss, repositioned };

  public:
    WaylandPopup() = default;
    WaylandPopup(const WaylandPopup &) = delete;
    auto operator=(const WaylandPopup &) -> WaylandPopup & = delete;
    ~WaylandPopup();
    auto open(WaylandConnection &connection, ffi::xdg_surface *parent, ffi::wl_seat *seat,
              Option<rstd::uint32_t> grab, rstd::int32_t x, rstd::int32_t y, Index scale,
              Serial request, const NativeMenu &menu) -> DesktopResult;
    auto surface() const -> ffi::wl_surface * { return surface_; }
    auto grabbed() const -> bool { return grabbed_; }
    auto request() const -> Serial { return request_; }
    auto done() const -> bool { return menu_.done(); }
    auto pending() const -> bool {
        return done() || (dirty_ && configured_ && (!slots_[0].busy || !slots_[1].busy));
    }
    void input(const InputEvent &event) {
        if (!done())
            dirty_ |= menu_.input(event);
    }
    void cancel() {
        if (!done())
            menu_.cancel();
    }
    void present();
    auto take_result() -> DesktopEvent { return menu_.take_result(); }
};
} // namespace vui::host::detail
