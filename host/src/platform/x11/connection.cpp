module vui.host;
import :platform.x11.connection;
import :platform.x11.ffi.xlib;
import rstd;

namespace vui::host::detail {
using namespace rstd::prelude;

void X11Connection::watch(ffi::Display *, char *data, int fd, int opening, char **) {
    auto &self = *reinterpret_cast<X11Connection *>(data);
    for (usize i {}; i < self.internal_.len(); i += usize(1)) {
        if (self.internal_[i].fd == fd) {
            self.internal_.remove(i);
            break;
        }
    }
    if (opening) {
        if (++self.generation_ == 0)
            ++self.generation_;
        self.internal_.push(X11InternalConnection { fd, self.generation_ });
    }
}

auto X11Connection::open(const char *name) -> Result<empty, X11ConnectionError> {
    if (display_)
        return Err(X11ConnectionError::State);
    api_ = ffi::XlibDispatch::open();
    if (api_.is_none())
        return Err(X11ConnectionError::Connect);
    auto keyboard = ffi::XkbDispatch::open();
    if (keyboard.is_err()) {
        close();
        return Err(X11ConnectionError::Connect);
    }
    xkb_ = Some(rstd::move(keyboard).unwrap());
    if (!api().XInitThreads()) {
        close();
        return Err(X11ConnectionError::Connect);
    }
    display_ = api().XOpenDisplay(name);
    if (!display_) {
        close();
        return Err(X11ConnectionError::Connect);
    }
    if (!api().XAddConnectionWatch(display_, watch, reinterpret_cast<char *>(this))) {
        close();
        return Err(X11ConnectionError::Watch);
    }
    watching_ = true;
    return Ok(empty {});
}

void X11Connection::close() {
    if (display_ && watching_)
        api().XRemoveConnectionWatch(display_, watch, reinterpret_cast<char *>(this));
    watching_ = false;
    if (display_)
        api().XCloseDisplay(display_);
    display_ = nullptr;
    // libXi's display and event-cookie hooks must remain valid through XCloseDisplay.
    xi_dispatch_ = None();
    api_ = None();
    xkb_ = None();
    internal_.clear();
}

auto X11Connection::xi_dispatch() -> const XiDispatch * {
    if (!display_)
        return nullptr;
    if (!xi_dispatch_)
        xi_dispatch_ = XiDispatch::open();
    return xi_dispatch_ ? &*xi_dispatch_ : nullptr;
}

auto X11Connection::current(X11InternalConnection item) const -> bool {
    for (auto entry : internal_)
        if (entry.fd == item.fd && entry.generation == item.generation)
            return true;
    return false;
}
} // namespace vui::host::detail
