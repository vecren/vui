module vui.host;
import :desktop;
import :platform.wayland.popup;
import :platform.wayland.connection;
import :platform.wayland.ffi;
import :platform.wayland.shm;
import :platform.linux.menu;
import vui;
import rstd;
using namespace rstd::prelude;

namespace vui::host::detail {
WaylandPopup::~WaylandPopup() {
    if (role_)
        ffi::destroy(role_);
    if (xdg_)
        ffi::xdg_surface_destroy(xdg_);
    if (surface_)
        ffi::wl_surface_destroy(surface_);
}

auto WaylandPopup::open(WaylandConnection &connection, ffi::xdg_surface *parent, ffi::wl_seat *seat,
                        Option<rstd::uint32_t> grab, rstd::int32_t x, rstd::int32_t y, Index scale,
                        Serial request, const NativeMenu &menu) -> DesktopResult {
    surface_ = ffi::wl_compositor_create_surface(connection.compositor());
    if (!surface_)
        return Err(DesktopPortalError::Failed);
    if (ffi::wl_surface_get_version(surface_) < ffi::WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)
        scale = 1;
    else if (scale > 1)
        ffi::wl_surface_set_buffer_scale(surface_, rstd::int32_t(scale));
    auto opened = menu_.open(request, menu, 384, scale);
    if (!opened)
        return opened;

    bool ready {};
    connection.with_shm([&](ffi::wl_shm *shm) {
        for (auto &slot : slots_) {
            if (!slot.buffer.create(shm, "vui-menu", menu_.width() * scale, menu_.height() * scale) ||
                ffi::wl_buffer_add_listener(slot.buffer.buffer(), &buffer_listener_, &slot))
                return;
        }
        ready = true;
    });
    if (!ready)
        return Err(DesktopPortalError::Unsupported);
    pixel_count_ = usize(menu_.width() * scale) * usize(menu_.height() * scale);
    xdg_ = ffi::xdg_wm_base_get_xdg_surface(connection.shell(), surface_);
    if (!xdg_ || ffi::xdg_surface_add_listener(xdg_, &surface_listener_, this))
        return Err(DesktopPortalError::Failed);
    role_ = ffi::create_popup(connection.shell(), xdg_, parent, x, y, rstd::int32_t(menu_.width()), rstd::int32_t(menu_.height()));
    if (!role_ || ffi::listen(role_, &popup_listener_, this))
        return Err(DesktopPortalError::Failed);
    request_ = request;
    if (seat && grab) {
        ffi::grab(role_, seat, *grab);
        grabbed_ = true;
    }
    // The first commit must be bufferless, even if menu pixels are already available.
    ffi::wl_surface_commit(surface_);
    return Ok(empty {});
}

void WaylandPopup::layout(void *data, ffi::xdg_popup *, rstd::int32_t, rstd::int32_t, rstd::int32_t width, rstd::int32_t height) {
    auto &popup = *static_cast<WaylandPopup *>(data);
    if (width != rstd::int32_t(popup.menu_.width()) || height != rstd::int32_t(popup.menu_.height()))
        popup.cancel();
}

void WaylandPopup::configure(void *data, ffi::xdg_surface *surface, rstd::uint32_t serial) {
    auto &popup = *static_cast<WaylandPopup *>(data);
    if (popup.done())
        return;
    ffi::xdg_surface_ack_configure(surface, serial);
    popup.configured_ = popup.dirty_ = true;
}

void WaylandPopup::present() {
    if (!configured_ || !dirty_ || done())
        return;
    // Buffer release makes a coalesced redraw eligible on the next dispatch.
    for (auto &slot : slots_) {
        if (slot.busy)
            continue;
        auto pixels = menu_.pixels();
        if (pixels.len() != pixel_count_) {
            cancel();
            return;
        }
        auto destination = slot.buffer.pixels();
        for (auto pixel : pixels)
            *destination++ = pixel;
        slot.busy = true;
        dirty_ = false;
        ffi::wl_surface_attach(surface_, slot.buffer.buffer());
        ffi::wl_surface_damage(surface_, rstd::int32_t(menu_.width()), rstd::int32_t(menu_.height()));
        ffi::wl_surface_commit(surface_);
        break;
    }
}
} // namespace vui::host::detail
