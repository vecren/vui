module vui.host;
import :platform.x11.window;
import :platform.x11.popup;
import :platform.x11.ffi.xlib;
import :platform.linux.menu;
import :platform.xkb;
import :desktop;
import :display;
import vui;
import rstd;
using namespace rstd::prelude;

namespace vui::host::detail {
auto X11Window::show_native_menu(Serial request, Point point, const NativeMenu &menu) -> DesktopResult {
    if (popup_)
        return Err(DesktopPortalError::Busy);
    auto origin = position();
    if (!origin)
        return Err(DesktopPortalError::Unavailable);
    auto d = display();
    const int screen = api().XDefaultScreen(d);
    Rect area { 0, 0, Scalar(api().XDisplayWidth(d, screen)), Scalar(api().XDisplayHeight(d, screen)) };
    point.x += origin->x;
    point.y += origin->y;
    auto outputs = displays_.snapshot();
    for (const auto &output : outputs.outputs)
        if (output.bounds && output.bounds->contains(point)) {
            area = output.usable_bounds ? *output.usable_bounds : *output.bounds;
            break;
        }
    auto popup = Box<X11Popup>::make();
    auto *model = &popup->menu;
    auto ready = model->open(request, menu, Index(rstd::min(area.height, Scalar(384))));
    if (!ready)
        return ready;
    auto axis = [](Scalar point, Scalar start, Scalar extent, Scalar length) {
        if (point + length > start + extent)
            point -= length;
        return int(rstd::cmp::max(start, rstd::min(point, start + extent - length)));
    };
    int x = axis(point.x, area.x, area.width, model->width()), y = axis(point.y, area.y, area.height, model->height());
    auto native = api().create_popup(d, window_, x, y, model->width(), model->height());
    if (!native)
        return Err(DesktopPortalError::Failed);
    const bool captured = pointer_grabbed_ || xi_.has_implicit_pointer_capture();
    // A core pointer grab cannot replace the parent's implicit XI2 grab.
    if (!ungrab_pointer(xi_.captured_master())) {
        api().XDestroyWindow(d, native);
        flush();
        return Err(DesktopPortalError::Busy);
    }
    pointer_grabbed_ = false;
    if (captured) {
        xi_.clear_pointer_buttons();
        InputEvent cancel;
        cancel.type = EventType::PointerCancel;
        cancel.cancel_reason = CancelReason::Native;
        emit(rstd::move(cancel));
    }
    if (api().XGrabPointer(d, native, 0, ffi::ButtonPressMask | ffi::ButtonReleaseMask | ffi::PointerMotionMask, ffi::GrabModeAsync, ffi::GrabModeAsync, 0, 0, ffi::CurrentTime) != ffi::GrabSuccess) {
        api().XDestroyWindow(d, native);
        flush();
        return Err(DesktopPortalError::Busy);
    }
    if (api().XGrabKeyboard(d, native, 0, ffi::GrabModeAsync, ffi::GrabModeAsync, ffi::CurrentTime) != ffi::GrabSuccess) {
        api().XUngrabPointer(d, ffi::CurrentTime);
        api().XDestroyWindow(d, native);
        flush();
        return Err(DesktopPortalError::Busy);
    }
    popup_ = Some(rstd::move(popup));
    (*popup_)->window = native;
    (*popup_)->request = request;
    if (!paint_popup()) {
        destroy_popup();
        popup_ = None();
        return Err(DesktopPortalError::Unsupported);
    }
    return Ok(empty {});
}
void X11Window::destroy_popup() {
    if (!popup_ || !(*popup_)->window)
        return;
    auto d = display();
    api().XUngrabKeyboard(d, ffi::CurrentTime);
    api().XUngrabPointer(d, ffi::CurrentTime);
    api().XDestroyWindow(d, (*popup_)->window);
    (*popup_)->window = 0;
    flush();
}
auto X11Window::paint_popup() -> bool {
    const auto &menu = (*popup_)->menu;
    auto painted = api().paint_popup(display(), (*popup_)->window, menu.width(), menu.height(), menu.pixels().as_raw_ptr());
    flush();
    return painted;
}
auto X11Window::popup_event(const ffi::XEvent &event) -> bool {
    if (event.xany.window != (*popup_)->window) {
        if (event.xany.window == window_ && (event.type == ffi::UnmapNotify || event.type == ffi::DestroyNotify ||
                                             (event.type == ffi::FocusOut && event.xfocus.mode != ffi::NotifyGrab && event.xfocus.mode != ffi::NotifyUngrab)))
            (void)cancel_native_menu((*popup_)->request);
        return false;
    }
    if (event.type == ffi::XlibDispatch::expose) {
        if (!event.xexpose.count)
            (void)paint_popup();
        return true;
    }
    InputEvent input;
    if (event.type == ffi::MotionNotify) {
        input.position = { Scalar(event.xmotion.x), Scalar(event.xmotion.y) };
    } else if (event.type == ffi::ButtonPress || event.type == ffi::ButtonRelease) {
        const auto &button = event.xbutton;
        input.position = { Scalar(button.x), Scalar(button.y) };
        if (button.button == 4 || button.button == 5) {
            if (event.type == ffi::ButtonRelease)
                return true;
            input.type = EventType::Wheel;
            input.scroll_delta.y = button.button == 4 ? -1 : 1;
            input.scroll_unit = ScrollUnit::Lines;
        } else {
            input.type = event.type == ffi::ButtonPress ? EventType::PointerDown : EventType::PointerUp;
            input.button = button.button == 1 ? PointerButton::Primary : PointerButton::Secondary;
        }
    } else if (event.type == ffi::KeyPress) {
        unsigned long symbol {};
        unsigned consumed {};
        api().XkbLookupKeySym(display(), event.xkey.keycode, event.xkey.state, &consumed, &symbol);
        input.type = EventType::KeyDown;
        input.key = key_from_symbol(symbol);
        input.modifiers = modifiers(event.xkey.state);
    } else
        return true;
    if ((*popup_)->menu.input(input))
        (void)paint_popup();
    if ((*popup_)->menu.done())
        destroy_popup();
    return true;
}
auto X11Window::cancel_native_menu(Serial request) -> bool {
    if (!menu_request_pending(request) || (*popup_)->menu.done())
        return false;
    (*popup_)->menu.cancel();
    destroy_popup();
    return true;
}
void X11Window::take_menu_events(Vec<DesktopEvent> &out) {
    if (popup_ && (*popup_)->menu.done()) {
        out.push((*popup_)->menu.take_result());
        popup_ = None();
    }
}
}
