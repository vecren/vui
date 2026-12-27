module vui.host;
import :platform.x11.clipboard;
import :platform.x11.ffi.xlib;
import vui.render;

namespace vui::host::detail {
using namespace rstd::prelude;
using namespace rstd::literals;

void X11Clipboard::finish(usize index, Option<ClipboardError> error) {
    auto request = requests_.remove(index);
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
    xlib_->XDestroyWindow(display_, request->window);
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

void X11Clipboard::open(const ffi::XlibDispatch &api, ffi::Display *display, ffi::Window root) {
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

auto X11Clipboard::request(Serial id, ClipboardRead read) -> Result<empty, ClipboardError> {
    if (!display_ || !root_)
        return Err(ClipboardError::Unavailable);
    if (!id)
        return Err(ClipboardError::Failed);
    if (!clipboard_ || !utf8_ || !property_ || !incr_)
        return Err(ClipboardError::Unsupported);
    if (requests_.len() >= usize(32))
        return Err(ClipboardError::Limit);
    for (const auto &pending : requests_)
        if (pending->id == id)
            return Err(ClipboardError::Failed);
    auto window = xlib_->XCreateSimpleWindow(display_, root_, 0, 0, 1, 1, 0, 0, 0);
    if (!window)
        return Err(ClipboardError::Failed);
    xlib_->XSelectInput(display_, window, ffi::PropertyChangeMask);
    auto request = Box<Request>::make();
    request->id = id;
    request->window = window;
    request->target = read == ClipboardRead::ImageOrText && targets_ ? targets_ : utf8_;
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
        if (event.type == ffi::SelectionNotify && event.xselection.selection == clipboard_ &&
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
