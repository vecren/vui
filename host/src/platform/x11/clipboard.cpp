module vui.host;
import :platform.x11.clipboard;
import :platform.x11.ffi.xlib;
import :platform.x11.clipboard_owner;
import :desktop;
import vui.render;

namespace vui::host::detail {
using namespace rstd::prelude;
using namespace rstd::literals;

void X11Clipboard::finish(usize index, Option<ClipboardError> error) {
    auto request = requests_.remove(index);
    xlib_->XDestroyWindow(display_, request->window);
    if (request->drop.source) {
        auto uris = error.is_none() && drops_.len() < usize(16) ? parse_file_drop(request->bytes.as_slice()) : Vec<String> {};
        finish_drop(request->drop, !uris.is_empty());
        if (!uris.is_empty())
            drops_.push(DesktopEvent::FileDrop(*request->drop.position, rstd::move(uris)));
        return;
    }
    InputEvent event;
    event.type = EventType::ClipboardResult;
    event.clipboard_request = request->id;
    if (error.is_none()) {
        if (request->image) {
            if (request->bytes.is_empty())
                error = Some(ClipboardError::Failed);
            else
                event.clipboard_image = ClipboardImage(*request->image, rstd::bytes::Bytes::from_vec(rstd::move(request->bytes)));
        } else if (request->target == ffi::XA_STRING) {
            String converted;
            for (auto byte : request->bytes) {
                auto value = u8(byte).to_primitive();
                if (!value) {
                    error = Some(ClipboardError::InvalidText);
                    break;
                }
                converted.push(char32_t(value));
                if (converted.len() > usize(limit)) {
                    error = Some(ClipboardError::Limit);
                    break;
                }
            }
            if (error.is_none())
                event.text = TextInput::create(converted.as_str()).unwrap();
        } else {
            auto decoded = rstd::str_::from_utf8(request->bytes.as_slice());
            if (decoded.is_err())
                error = Some(ClipboardError::InvalidText);
            else {
                auto chars = decoded.unwrap()->chars();
                for (auto cp = chars.next(); cp.is_some(); cp = chars.next())
                    if (!cp->to_primitive()) {
                        error = Some(ClipboardError::InvalidText);
                        break;
                    }
                if (error.is_none())
                    event.text = TextInput::create(decoded.unwrap()).unwrap();
            }
        }
    }
    event.clipboard_error = error;
    emit_(sink_, rstd::move(event));
}

void X11Clipboard::property(usize index, bool initial) {
    auto &request = *requests_[index];
    ffi::Atom type {};
    int format {};
    unsigned long count {}, after {};
    unsigned char *data {};
    const auto maximum = request.image ? ClipboardImage::limit : limit;
    auto result = xlib_->XGetWindowProperty(display_, request.window, property_, 0, long((maximum + 3) / 4 + 1), 1, ffi::AnyPropertyType, &type, &format, &count, &after, &data);
    if (result != ffi::Success) {
        if (data)
            xlib_->XFree(data);
        finish(index, Some(ClipboardError::Failed));
        return;
    }
    if (initial && request.target == targets_) {
        request.target = utf8_;
        if (type == ffi::XA_ATOM && format == 32 && !after && data) {
            const auto *atoms = reinterpret_cast<const ffi::Atom *>(data);
            for (unsigned i {}; i < ClipboardImage::format_count && !request.image; ++i)
                for (unsigned long j {}; j < count; ++j)
                    if (images_[i] && atoms[j] == images_[i]) {
                        request.image = Some(ClipboardImageFormat(i));
                        request.target = images_[i];
                        break;
                    }
        }
        if (data)
            xlib_->XFree(data);
        if (after)
            xlib_->XDeleteProperty(display_, request.window, property_);
        convert(request);
        return;
    }
    if (initial && type == incr_) {
        bool valid = format == 32 && count <= 1 && !after && (!count || data);
        if (data)
            xlib_->XFree(data);
        if (!valid) {
            finish(index, Some(ClipboardError::Failed));
            return;
        }
        request.incremental = true;
        xlib_->XFlush(display_);
        return;
    }
    if (type != request.target || format != 8 || (count && !data)) {
        if (data)
            xlib_->XFree(data);
        finish(index, Some(request.image ? ClipboardError::Failed : ClipboardError::InvalidText));
        return;
    }
    if (after || count > maximum || request.bytes.len() > usize(maximum - count)) {
        if (data)
            xlib_->XFree(data);
        if (!request.incremental) {
            finish(index, Some(ClipboardError::Limit));
            return;
        }
        request.bytes.clear();
        request.overflow = true;
        if (after)
            xlib_->XDeleteProperty(display_, request.window, property_);
        return;
    }
    if (request.overflow) {
        if (data)
            xlib_->XFree(data);
        if (!count)
            finish(index, Some(ClipboardError::Limit));
        return;
    }
    if (count)
        request.bytes.extend_from_bytes(slice<rstd::byte>::from_raw_parts(reinterpret_cast<const rstd::byte *>(data), usize(count)));
    if (data)
        xlib_->XFree(data);
    if (!request.incremental || !count)
        finish(index);
}

void X11Clipboard::open(const ffi::XlibDispatch &api, ffi::Display *display, ffi::Window root, ffi::Window window,
                        const X11ClipboardOwner &peer) {
    window_ = window;
    peer_ = &peer;
    xlib_ = &api;
    display_ = display;
    root_ = root;
    clipboard_ = xlib_->XInternAtom(display, "CLIPBOARD", 0);
    utf8_ = xlib_->XInternAtom(display, "UTF8_STRING", 0);
    targets_ = xlib_->XInternAtom(display, "TARGETS", 0);
    for (unsigned i {}; i < ClipboardImage::format_count; ++i)
        images_[i] = xlib_->XInternAtom(display, ClipboardImage::mime_types[i], 0);
    property_ = xlib_->XInternAtom(display, "_VUI_CLIPBOARD", 0);
    incr_ = xlib_->XInternAtom(display, "INCR", 0);
}

void X11Clipboard::set_file_drop(bool enabled) {
    if (!display_ || drops_enabled_ == enabled)
        return;
    if (enabled) {
        aware_ = xlib_->XInternAtom(display_, "XdndAware", 0);
        enter_ = xlib_->XInternAtom(display_, "XdndEnter", 0);
        leave_ = xlib_->XInternAtom(display_, "XdndLeave", 0);
        position_ = xlib_->XInternAtom(display_, "XdndPosition", 0);
        status_ = xlib_->XInternAtom(display_, "XdndStatus", 0);
        drop_ = xlib_->XInternAtom(display_, "XdndDrop", 0);
        finished_ = xlib_->XInternAtom(display_, "XdndFinished", 0);
        type_list_ = xlib_->XInternAtom(display_, "XdndTypeList", 0);
        selection_ = xlib_->XInternAtom(display_, "XdndSelection", 0);
        copy_ = xlib_->XInternAtom(display_, "XdndActionCopy", 0);
        uri_list_ = xlib_->XInternAtom(display_, "text/uri-list", 0);
        const unsigned long version = 5;
        xlib_->XChangeProperty(display_, window_, aware_, ffi::XA_ATOM, 32, ffi::PropModeReplace, reinterpret_cast<const unsigned char *>(&version), 1);
    } else {
        xlib_->XDeleteProperty(display_, window_, aware_);
        drag_ = {};
        drops_.clear();
        for (usize i {}; i < requests_.len();)
            if (requests_[i]->drop.source)
                finish(i, Some(ClipboardError::Unavailable));
            else
                ++i;
    }
    drops_enabled_ = enabled;
    xlib_->XFlush(display_);
}

void X11Clipboard::finish_drop(const Drag &drag, bool accepted) {
    auto success = accepted && drag.version >= 5;
    peer_->send_message(drag.source, finished_, { rstd::uint32_t(window_), success ? 1u : 0u, success ? rstd::uint32_t(copy_) : 0u, 0, 0 });
}

auto X11Clipboard::client_message(const ffi::XEvent &event, Rect content) -> bool {
    const auto &message = event.xclient;
    if (!drops_enabled_ || message.format != 32)
        return false;
    auto source = rstd::uint32_t(message.data.l[0]);
    if (!source)
        return false;
    auto type = message.message_type;
    if (type == enter_) {
        auto flags = rstd::uint32_t(message.data.l[1]);
        drag_ = { source, flags >> 24 };
        if (drag_.version >= 3 && drag_.version <= 5) {
            if (flags & 1)
                drag_.uri_list = peer_->offers_type(source, type_list_, uri_list_);
            else
                for (unsigned i = 2; i < 5; ++i)
                    drag_.uri_list |= ffi::Atom(message.data.l[i]) == uri_list_;
        }
        return true;
    }
    if (source != drag_.source)
        return false;
    if (type == leave_)
        drag_ = {};
    else if (type == position_) {
        auto packed = rstd::uint32_t(message.data.l[2]);
        bool accept = drag_.uri_list && drops_.len() < usize(16) && requests_.len() < usize(32);
        if (accept)
            drag_.position = Some(Point { Scalar(rstd::int16_t(packed >> 16)), Scalar(rstd::int16_t(packed)) });
        else
            drag_.position = None();
        peer_->send_message(source, status_, { rstd::uint32_t(window_), accept ? 3u : 2u, 0, 0, accept ? rstd::uint32_t(copy_) : 0u });
    } else if (type == drop_) {
        auto drag = rstd::exchange(drag_, Drag {});
        int x {}, y {};
        ffi::Window child {};
        if (drag.position && xlib_->XTranslateCoordinates(display_, root_, window_, int(drag.position->x), int(drag.position->y), &x, &y, &child) &&
            content.contains({ Scalar(x), Scalar(y) })) {
            drag.position = Some(Point { x - content.x, y - content.y });
            if (start(0, uri_list_, drag, rstd::uint32_t(message.data.l[2])).is_ok())
                return true;
        }
        finish_drop(drag, false);
    } else
        return false;
    return true;
}

auto X11Clipboard::request(Serial id, ClipboardRead read) -> Result<empty, ClipboardError> {
    if (!display_ || !root_)
        return Err(ClipboardError::Unavailable);
    if (!id)
        return Err(ClipboardError::Failed);
    if (!clipboard_ || !utf8_ || !property_ || !incr_)
        return Err(ClipboardError::Unsupported);
    for (const auto &pending : requests_)
        if (pending->id == id)
            return Err(ClipboardError::Failed);
    return start(id, read == ClipboardRead::ImageOrText && targets_ ? targets_ : utf8_, {}, ffi::CurrentTime);
}

auto X11Clipboard::start(Serial id, ffi::Atom target, Drag drop, rstd::uint32_t timestamp) -> Result<empty, ClipboardError> {
    if (requests_.len() >= usize(32))
        return Err(ClipboardError::Limit);
    auto window = xlib_->XCreateSimpleWindow(display_, root_, 0, 0, 1, 1, 0, 0, 0);
    if (!window)
        return Err(ClipboardError::Failed);
    xlib_->XSelectInput(display_, window, ffi::PropertyChangeMask);
    auto request = Box<Request>::make();
    request->id = id;
    request->window = window;
    request->target = target;
    request->timestamp = timestamp;
    request->drop = drop;
    auto time = now();
    request->deadline = time > ~Serial {} - timeout_ns ? ~Serial {} : time + timeout_ns;
    convert(*request);
    requests_.push(rstd::move(request));
    return Ok(empty {});
}

auto X11Clipboard::event(const ffi::XEvent &event) -> bool {
    if (event.type != ffi::SelectionNotify && event.type != ffi::PropertyNotify)
        return false;
    for (usize i {}; i < requests_.len(); i += usize(1)) {
        auto &request = *requests_[i];
        if (event.xany.window != request.window)
            continue;
        if (event.type == ffi::SelectionNotify && event.xselection.selection == (request.drop.source ? selection_ : clipboard_) &&
            event.xselection.target == request.target && !request.incremental) {
            if (!event.xselection.property) {
                if (request.target == targets_ || request.image) {
                    request.image = None();
                    request.target = utf8_;
                    convert(request);
                } else if (request.target == utf8_) {
                    request.target = ffi::XA_STRING;
                    convert(request);
                } else
                    finish(i, Some(ClipboardError::Unsupported));
            } else if (event.xselection.property == property_)
                property(i, true);
            else
                finish(i, Some(ClipboardError::Failed));
        } else if (event.type == ffi::PropertyNotify && request.incremental && event.xproperty.atom == property_ &&
                   event.xproperty.state == ffi::PropertyNewValue)
            property(i, false);
        return true;
    }
    return false;
}

void X11Clipboard::expire() {
    auto time = now();
    for (usize i {}; i < requests_.len();)
        if (requests_[i]->deadline <= time)
            finish(i, Some(requests_[i]->overflow ? ClipboardError::Limit : ClipboardError::Unavailable));
        else
            i += usize(1);
}

auto X11Clipboard::wait(Index milliseconds) const -> Index {
    auto time = now();
    for (const auto &request : requests_) {
        if (request->deadline <= time)
            return 0;
        auto delta = request->deadline - time;
        auto delay = delta / 1'000'000 + (delta % 1'000'000 != 0);
        if (delay < milliseconds)
            milliseconds = Index(delay);
    }
    return milliseconds;
}
} // namespace vui::host::detail
