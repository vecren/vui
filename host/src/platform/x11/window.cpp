module vui.host;
import :platform.linux.ffi;
import :platform.input;
import :platform.linux.poll;
import :platform.linux.chrome;
import :platform.x11.popup;
import :desktop;
import :platform.x11.window;
import :platform.window_owner;
import :platform.x11.connection;
import :platform.x11.input;
import :platform.x11.clipboard;
import :platform.x11.clipboard_owner;
import :platform.x11.state;
import :platform.x11.displays;
import :platform.x11.icon;
import :platform.x11.ffi.xlib;
import :platform.x11.ffi.xi2;
import :platform.xkb;
import :platform.x11.text;
import vvk;
import vui.render;
import :window;

namespace vui::host::detail {
using namespace rstd::prelude;
using namespace rstd::literals;

namespace {
auto startup_time(ref<str> id) -> rstd::uint32_t {
    if (auto parts = id.rsplit_once("_TIME"_str)) {
        auto digits = parts->get<1>();
        if (!digits.starts_with("+"_str))
            if (auto parsed = rstd::from_str<rstd::u32>(digits))
                return parsed->to_primitive();
    }
    return ffi::CurrentTime;
}
} // namespace

void X11Window::emit(InputEvent input) {
    switch (input.type) {
    case EventType::PointerMove:
    case EventType::PointerDown:
    case EventType::PointerUp:
    case EventType::Wheel:
    case EventType::WindowPointerEnter:
    case EventType::WindowPointerLeave:
        input.position = content_point(input.position);
        break;
    default:
        break;
    }
    dropped_input_ += input_.push(rstd::move(input), clipboard_.pending(), [&](InputEvent &queued) {
        if (!queued.sample_time.clock) {
            auto now = rstd::time::Instant::now().duration_since_epoch().as_nanos().to_primitive();
            queued.sample_time = { sample_clock_, now > ~Serial {} ? ~Serial {} : Serial(now), 1, TimeOrigin::Received };
        }
        queued.coordinate_generation = revision_ + 1;
        if (trace_input_)
            queued.stamp = input_trace_.stamp();
    });
}

auto X11Window::native_time(rstd::uint32_t value) -> SampleTime {
    auto sample = native_clock_.sample(value);
    if (sample.discontinuity) {
        InputEvent reset;
        reset.type = EventType::InputReset;
        emit(rstd::move(reset));
    }
    return sample.time;
}

auto X11Window::open(const char *title, rstd::uint32_t width, rstd::uint32_t height, const char *display,
                     WindowDecoration decoration, const char *app_id, ClientShadow shadow, Scalar corner_radius,
                     WindowTransparency transparency, WindowIcon icon, ffi::Window parent) -> Result<empty, X11WindowError> {
    if (window_)
        return Err(X11WindowError::State);
    if (!title || !width || !height || width > 32768 || height > 32768)
        return Err(X11WindowError::InvalidSize);
    if (connection_.open(display).is_err())
        return Err(X11WindowError::Connection);
    auto native = connection_.display();
    auto screen = api().XDefaultScreen(native);
    auto root = api().XRootWindow(native, screen);
    if (parent) {
        // The embedder owns the frame, position and size: fill its window.
        ffi::Window parent_root {};
        int x {}, y {};
        unsigned parent_width {}, parent_height {}, border {}, depth {};
        if (!api().XGetGeometry(native, parent, &parent_root, &x, &y, &parent_width, &parent_height, &border, &depth))
            return fail(X11WindowError::Window);
        if (parent_width && parent_height && parent_width <= 32768 && parent_height <= 32768) {
            width = parent_width;
            height = parent_height;
        }
        decoration = WindowDecoration::System;
        transparency = WindowTransparency::Opaque;
    }
    const auto container = parent ? parent : root;
    if (transparency == WindowTransparency::Transparent ||
        (transparency == WindowTransparency::Default && decoration != WindowDecoration::System))
        window_ = appearance_.create_window(api(), native, screen, container, width, height, colormap_);
    if (!window_)
        window_ = api().XCreateSimpleWindow(native, container, 0, 0, width, height, 0, 0, 0);
    if (!window_)
        return fail(X11WindowError::Window);
    if (app_id) {
        auto id = const_cast<char *>(app_id);
        ffi::XClassHint hint { id, id };
        if (!api().XSetClassHint(native, window_, &hint))
            return fail(X11WindowError::Protocol);
    }
    ffi::XSizeHints hints {};
    hints.flags = ffi::PWinGravity;
    hints.win_gravity = ffi::StaticGravity;
    api().XSetWMNormalHints(native, window_, &hints);
    protocols_ = api().XInternAtom(native, "WM_PROTOCOLS", 0);
    delete_window_ = api().XInternAtom(native, "WM_DELETE_WINDOW", 0);
    supported_atom_ = api().XInternAtom(native, "_NET_SUPPORTED", 0);
    state_atom_ = api().XInternAtom(native, "_NET_WM_STATE", 0);
    fullscreen_atom_ = api().XInternAtom(native, "_NET_WM_STATE_FULLSCREEN", 0);
    maximized_horizontal_atom_ = api().XInternAtom(native, "_NET_WM_STATE_MAXIMIZED_HORZ", 0);
    maximized_vertical_atom_ = api().XInternAtom(native, "_NET_WM_STATE_MAXIMIZED_VERT", 0);
    move_resize_atom_ = api().XInternAtom(native, "_NET_WM_MOVERESIZE", 0);
    icon_atom_ = api().XInternAtom(native, "_NET_WM_ICON", 0);
    auto wm_state = api().XInternAtom(native, "WM_STATE", 0);
    auto desktop = api().XInternAtom(native, "_NET_CURRENT_DESKTOP", 0);
    auto workarea = api().XInternAtom(native, "_NET_WORKAREA", 0);
    if (!protocols_ || !delete_window_ || !api().XSetWMProtocols(native, window_, &delete_window_, 1))
        return fail(X11WindowError::Protocol);
    decoration_policy_ = decoration;
    shadow_style_ = shadow;
    corner_radius_ = corner_radius;
    auto edge_constraints = wants_alpha() && decoration != WindowDecoration::System
                                ? api().XInternAtom(native, "_GTK_EDGE_CONSTRAINTS", 0)
                                : 0;
    if (wants_alpha() && decoration != WindowDecoration::System && shadow != ClientShadow::None &&
        appearance_.probe_input_shape(native)) {
        input_shape_ = true;
        frame_extents_atom_ = api().XInternAtom(native, "_GTK_FRAME_EXTENTS", 0);
    }
    if (decoration != WindowDecoration::System) {
        auto motif = api().XInternAtom(native, "_MOTIF_WM_HINTS", 0);
        if (!motif)
            return fail(X11WindowError::Protocol);
        const unsigned long decorations_hint = 1ul << 1;
        const unsigned long hints[] { decorations_hint, 0, 0, 0, 0 };
        api().XChangeProperty(native, window_, motif, motif, 32, ffi::PropModeReplace, reinterpret_cast<const unsigned char *>(hints), 5);
    }
    width_ = width;
    height_ = height;
    minimum_width_ = minimum_height_ = 0;
    revision_ = 0;
    close_requested_ = false;
    int supported {};
    detectable_repeat_ = api().XkbSetDetectableAutoRepeat(native, 1, &supported) && supported;
    api().XStoreName(native, window_, title);
    set_icon(icon);
    auto event_mask = ffi::StructureNotifyMask | ffi::PointerMotionMask | ffi::ButtonPressMask |
                      ffi::ButtonReleaseMask | ffi::FocusChangeMask | ffi::EnterWindowMask | ffi::LeaveWindowMask |
                      ffi::KeyPressMask | ffi::KeyReleaseMask | ffi::ExposureMask;
    api().XSelectInput(native, window_, event_mask);
    if (parent) {
        parent_ = parent;
        // Follow the embedder's size. Other clients may select StructureNotify on the same window.
        api().XSelectInput(native, parent, ffi::StructureNotifyMask);
        // XEmbed protocol version 0, XEMBED_MAPPED.
        auto xembed_info = api().XInternAtom(native, "_XEMBED_INFO", 0);
        const unsigned long info[] { 0, 1 };
        if (xembed_info)
            api().XChangeProperty(native, window_, xembed_info, xembed_info, 32, ffi::PropModeReplace, reinterpret_cast<const unsigned char *>(info), 2);
    }
    api().XSync(native, 0);
    (void)state_.open(api().XDisplayString(native), root, window_, supported_atom_, state_atom_, fullscreen_atom_, wm_state, maximized_horizontal_atom_, maximized_vertical_atom_, move_resize_atom_, frame_extents_atom_, edge_constraints);
    (void)displays_.open(api().XDisplayString(native), root, window_, desktop, workarea);
    xi_.open(connection_, window_, root);
    if (decoration != WindowDecoration::System)
        xi_.set_chrome_handler([](void *data, const ffi::XIDeviceEvent &event) {
            auto &self = *static_cast<X11Window *>(data);
            auto position = self.content_point({ event.event_x, event.event_y });
            Point root { event.root_x, event.root_y };
            if (event.evtype == ffi::XI_Motion)
                return self.chrome_motion(position, root, event.deviceid, event.buttons.mask_len > 0 && event.buttons.mask && (event.buttons.mask[0] & 2));
            return self.chrome_button(position, root, event.deviceid, event.evtype == ffi::XI_ButtonPress, rstd::uint32_t(event.time));
        });
    clipboard_.open(api(), native, root, window_, clipboard_owner_);
    (void)clipboard_owner_.open(api().XDisplayString(native));
    if (!text_.open(api(), connection_.xkb_dispatch(), native, window_, event_mask))
        return fail(X11WindowError::Connection);
    api().XMapWindow(native, window_);
    api().XFlush(native);
    return Ok(empty {});
}

void X11Window::set_icon(const WindowIcon &icon, const gpu::Renderer *renderer) {
    if (!window_)
        return;
    set_net_wm_icon(api(), display(), window_, icon_atom_, icon, renderer);
    flush();
}

auto X11Window::content_insets() const -> Insets {
    if (width_ <= shadow_insets_.left + shadow_insets_.right || height_ <= shadow_insets_.top + shadow_insets_.bottom)
        return {};
    return shadow_insets_;
}

auto X11Window::width() const -> rstd::uint32_t {
    const auto insets = content_insets();
    return width_ - rstd::uint32_t(insets.left + insets.right);
}

auto X11Window::height() const -> rstd::uint32_t {
    const auto insets = content_insets();
    return height_ - rstd::uint32_t(insets.top + insets.bottom);
}

auto X11Window::content_point(Point native) const -> Point {
    const auto insets = content_insets();
    return { native.x - insets.left, native.y - insets.top };
}

auto X11Window::surface_info() const -> SurfaceInfo {
    if (!window_)
        return { .generation = revision_ + 1 };
    const auto size = Size { Scalar(width()), Scalar(height()) };
    SurfaceInfo info { size, 1, revision_ + 1, Some(PixelSize { width(), height() }) };
    if (!transparent_ || decoration_policy_ == WindowDecoration::System || constrained_)
        return info;
    const auto radius = rstd::cmp::min(corner_radius_, rstd::cmp::min(size.width, size.height) / 2);
    info.corners = { radius, radius, radius, radius };
    const auto insets = content_insets();
    if (insets != Insets {})
        info.presentation = Some(SurfacePresentation { { width_, height_ }, Index(insets.left), Index(insets.top), insets, Some(client_shadow(shadow_style_, focused_)) });
    return info;
}

void X11Window::configure_presentation(bool transparent) {
    transparent = transparent && wants_alpha();
    if (transparent_ != transparent) {
        transparent_ = transparent;
        ++revision_;
        update_appearance();
    }
}

void X11Window::composite_alpha_changed(VkCompositeAlphaFlagBitsKHR alpha) {
    *pending_transparency_.lock().unwrap() = Some(alpha == VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR);
}

void X11Window::update_input_region() {
    if (!input_shape_)
        return;
    const auto insets = content_insets();
    if (insets != Insets {})
        appearance_.set_input_region(display(), window_, short(insets.left), short(insets.top), static_cast<unsigned short>(width()), static_cast<unsigned short>(height()));
    else
        appearance_.reset_input_region(display(), window_);
}

void X11Window::update_appearance() {
    if (!window_ || !wants_alpha() || decoration_policy_ == WindowDecoration::System)
        return;
    const auto constrained = state_.constrained();
    const auto padding = transparent_ && !constrained && input_shape_ && state_.supports_frame_extents()
                             ? active_client_shadow.insets()
                             : Insets {};
    const auto was_constrained = rstd::exchange(constrained_, constrained);
    if (was_constrained != constrained)
        ++revision_;
    if (padding == shadow_insets_)
        return;
    const auto content_width = width(), content_height = height();
    shadow_insets_ = padding;
    ++revision_;
    const unsigned long extents[] { static_cast<unsigned long>(padding.left), static_cast<unsigned long>(padding.right), static_cast<unsigned long>(padding.top), static_cast<unsigned long>(padding.bottom) };
    api().XChangeProperty(display(), window_, frame_extents_atom_, ffi::XA_CARDINAL, 32, ffi::PropModeReplace, reinterpret_cast<const unsigned char *>(extents), 4);
    update_input_region();
    if (minimum_width_ || minimum_height_)
        update_minimum_hint();
    // The WM owns constrained geometry and restores the floating window on exit.
    if (!was_constrained && !constrained)
        (void)resize(content_width, content_height);
    flush();
}

auto X11Window::dispatch_state() -> bool {
    const auto revision = revision_;
    if (auto transparent = pending_transparency_.lock().unwrap()->take())
        configure_presentation(*transparent);
    state_.dispatch();
    const bool changed = state_.take_changed();
    if (changed)
        update_appearance();
    return changed || revision != revision_;
}

void X11Window::set_focused(bool focused) {
    if (rstd::exchange(focused_, focused) != focused && shadow_insets_ != Insets {})
        ++revision_;
}

void X11Window::focus_embedded(rstd::uint32_t time) {
    if (!window_ || !parent_ || focused_)
        return;
    // Without a window manager in between, nothing else gives the embedded window focus,
    // and input is ignored while the window is unfocused.
    api().XSetInputFocus(display(), window_, ffi::RevertToParent, time);
    set_focused(true);
    text_.focus(true);
    InputEvent input;
    input.type = EventType::WindowFocusGained;
    emit(rstd::move(input));
}

auto X11Window::resize(rstd::uint32_t width, rstd::uint32_t height) -> Result<empty, X11WindowError> {
    if (!window_)
        return Err(X11WindowError::State);
    if (!width || !height || width > 32768 || height > 32768)
        return Err(X11WindowError::InvalidSize);
    if (parent_)
        return Ok(empty {}); // The embedder decides the size.
    api().XResizeWindow(display(), window_, width + unsigned(shadow_insets_.left + shadow_insets_.right), height + unsigned(shadow_insets_.top + shadow_insets_.bottom));
    api().XFlush(connection_.display());
    return Ok(empty {});
}

auto X11Window::set_minimum_size(rstd::uint32_t width, rstd::uint32_t height) -> Result<empty, X11WindowError> {
    if (!window_)
        return Err(X11WindowError::State);
    if (width > 32768 || height > 32768)
        return Err(X11WindowError::InvalidSize);
    minimum_width_ = width;
    minimum_height_ = height;
    update_minimum_hint();
    flush();
    return Ok(empty {});
}

void X11Window::update_minimum_hint() {
    ffi::XSizeHints hints {};
    long supplied {};
    (void)api().XGetWMNormalHints(display(), window_, &hints, &supplied);
    hints.flags &= ~ffi::PMinSize;
    if (minimum_width_ || minimum_height_) {
        hints.flags |= ffi::PMinSize;
        hints.min_width = int(minimum_width_) + int(shadow_insets_.left + shadow_insets_.right);
        hints.min_height = int(minimum_height_) + int(shadow_insets_.top + shadow_insets_.bottom);
    }
    api().XSetWMNormalHints(display(), window_, &hints);
}

auto X11Window::position() const -> Option<Point> {
    if (!window_)
        return None();
    auto display = connection_.display();
    auto root = api().XRootWindow(display, api().XDefaultScreen(display));
    ffi::Window child {};
    int x {}, y {};
    if (!api().XTranslateCoordinates(display, window_, root, 0, 0, &x, &y, &child))
        return None();
    const auto insets = content_insets();
    return Some(Point { Scalar(x) + insets.left, Scalar(y) + insets.top });
}

auto X11Window::set_position(int x, int y) -> Result<empty, X11WindowError> {
    if (!window_)
        return Err(X11WindowError::State);
    if (parent_)
        return Err(X11WindowError::State);
    const auto insets = content_insets();
    constexpr auto minimum = -2147483647 - 1;
    api().XMoveWindow(display(), window_, rstd::cmp::max(x, minimum + int(insets.left)) - int(insets.left), rstd::cmp::max(y, minimum + int(insets.top)) - int(insets.top));
    api().XFlush(connection_.display());
    return Ok(empty {});
}

auto X11Window::minimize() -> bool {
    if (!window_)
        return false;
    auto display = connection_.display();
    auto result = api().XIconifyWindow(display, window_, api().XDefaultScreen(display));
    api().XFlush(display);
    return result != 0;
}

auto X11Window::restore() -> bool {
    if (!window_)
        return false;
    auto display = connection_.display();
    auto result = api().XMapWindow(display, window_);
    api().XFlush(display);
    return result != 0;
}

auto X11Window::request_activation(ref<str> token) -> Result<empty, WindowActionError> {
    if (!window_)
        return Err(WindowActionError::Unavailable);
    constexpr auto max_startup_id_bytes = 4096u;
    const auto bytes = token->as_bytes();
    const auto size = bytes.len().to_primitive();
    if (size > max_startup_id_bytes || token.find("\0"_str))
        return Err(WindowActionError::Failed);

    auto native = display();
    auto active = api().XInternAtom(native, "_NET_ACTIVE_WINDOW", 0);
    if (!active)
        return Err(WindowActionError::Failed);
    if (size) {
        auto property = api().XInternAtom(native, "_NET_STARTUP_ID", 0);
        auto utf8 = api().XInternAtom(native, "UTF8_STRING", 0);
        if (!property || !utf8 ||
            !api().XChangeProperty(native, window_, property, utf8, 8, ffi::PropModeReplace, reinterpret_cast<const unsigned char *>(bytes.as_raw_ptr()), int(size)))
            return Err(WindowActionError::Failed);
    }

    // Mapping an already mapped window is a no-op, even if our minimized state is stale.
    if (!restore())
        return Err(WindowActionError::Failed);
    ffi::XEvent event {};
    event.xclient.type = ffi::ClientMessage;
    event.xclient.window = window_;
    event.xclient.message_type = active;
    event.xclient.format = 32;
    event.xclient.data.l[0] = 1;
    event.xclient.data.l[1] = long(startup_time(token));
    auto root = api().XRootWindow(native, api().XDefaultScreen(native));
    auto sent = api().XSendEvent(native, root, 0, ffi::SubstructureNotifyMask | ffi::SubstructureRedirectMask, &event);
    api().XFlush(native);
    if (!sent)
        return Err(WindowActionError::Failed);
    return Ok(empty {});
}

auto X11Window::set_fullscreen(bool enabled) -> bool { return request_wm_state(enabled, fullscreen_atom_); }

auto X11Window::request_wm_state(bool enabled, ffi::Atom first, ffi::Atom second) -> bool {
    if (!window_)
        return false;
    auto display = connection_.display();
    auto root = api().XRootWindow(display, api().XDefaultScreen(display));
    ffi::XEvent event {};
    event.xclient.type = ffi::ClientMessage;
    event.xclient.window = window_;
    event.xclient.message_type = state_atom_;
    event.xclient.format = 32;
    event.xclient.data.l[0] = enabled ? 1 : 0;
    event.xclient.data.l[1] = long(first);
    event.xclient.data.l[2] = long(second);
    event.xclient.data.l[3] = 1;
    auto result =
        api().XSendEvent(display, root, 0, ffi::SubstructureNotifyMask | ffi::SubstructureRedirectMask, &event);
    api().XFlush(display);
    return result != 0;
}

auto X11Window::set_maximized(bool enabled) -> Result<empty, WindowActionError> {
    auto supported = maximize_supported();
    if (supported.is_none())
        return Err(WindowActionError::Unavailable);
    if (!*supported)
        return Err(WindowActionError::Unsupported);
    if (!request_wm_state(enabled, maximized_horizontal_atom_, maximized_vertical_atom_))
        return Err(WindowActionError::Failed);
    return Ok(empty {});
}

auto X11Window::set_chrome_regions(slice<WindowChromeRegion> regions, Serial generation)
    -> Result<empty, WindowActionError> {
    if (!window_)
        return Err(WindowActionError::Unavailable);
    if (decoration_policy_ == WindowDecoration::System)
        return Err(WindowActionError::Unsupported);
    if (!generation || generation > revision_ + 1 || !valid_window_chrome_regions(regions))
        return Err(WindowActionError::Failed);
    if (generation == revision_ + 1) {
        chrome_regions_ = Vec<WindowChromeRegion>::from(regions);
        chrome_generation_ = generation;
        if (regions.is_empty())
            cancel_caption();
    }
    return Ok(empty {});
}

auto X11Window::resize_edges(Point position) const -> unsigned {
    const auto size = Size { Scalar(width()), Scalar(height()) };
    if (decoration_policy_ == WindowDecoration::System || !state_.supports_move_resize() ||
        fullscreen() == Some(true) || maximized() == Some(true) || (transparent_ && constrained_) ||
        !Rect { 0, 0, size.width, size.height }.contains(position))
        return 0;
    return chrome_resize_edges(position, size);
}

void X11Window::update_chrome_cursor(unsigned edges) {
    if (chrome_cursor_edges_ == edges)
        return;
    chrome_cursor_edges_ = edges;
    update_pointer_cursor();
}

void X11Window::set_pointer_cursor(Option<PointerCursorState> state) {
    if (pointer_cursor_ == state)
        return;
    pointer_cursor_ = state;
    update_pointer_cursor();
}

auto X11Window::load_control_cursor(CursorShape shape) -> ffi::Cursor {
    if (shape == CursorShape::Arrow)
        return 0;
    if (!cursor_library_checked_) {
        cursor_library_checked_ = true;
        auto opened = rstd::dlopn::Library::open(rstd::ffi::CStr::from_ptr("libXcursor.so.1"));
        if (opened) {
            auto library = rstd::move(opened).unwrap();
            auto load = library.symbol<LoadCursor>(rstd::ffi::CStr::from_ptr("XcursorLibraryLoadCursor"));
            if (load && *load) {
                load_cursor_ = *load;
                cursor_library_ = Some(rstd::move(library));
            }
        }
    }
    if (shape == CursorShape::Text)
        return api().XCreateFontCursor(display(), ffi::XC_xterm);
    if (shape == CursorShape::PointingHand) {
        if (load_cursor_)
            for (const auto *name : { "pointing_hand", "pointer", "hand1" })
                if (const auto cursor = load_cursor_(display(), name))
                    return cursor;
        return api().XCreateFontCursor(display(), ffi::XC_hand2);
    }
    const bool grabbing = shape == CursorShape::Grabbing;
    if (load_cursor_) {
        auto cursor = load_cursor_(display(), grabbing ? "grabbing" : "grab");
        if (!cursor)
            cursor = load_cursor_(display(), grabbing ? "closedhand" : "openhand");
        if (cursor)
            return cursor;
    }
    return api().XCreateFontCursor(display(), grabbing ? ffi::XC_hand1 : ffi::XC_hand2);
}

void X11Window::update_pointer_cursor() {
    if (!window_)
        return;
    const auto edges = pointer_cursor_ && pointer_cursor_->captured ? 0u : chrome_cursor_edges_;
    const auto control = edges || !pointer_cursor_ ? None<CursorShape>() : Some(CursorShape(pointer_cursor_->shape));
    if (applied_cursor_edges_ == edges && applied_control_cursor_ == control)
        return;
    unsigned shape {};
    switch (edges) {
    case ChromeTop | ChromeLeft:
        shape = ffi::XC_top_left_corner;
        break;
    case ChromeTop | ChromeRight:
        shape = ffi::XC_top_right_corner;
        break;
    case ChromeBottom | ChromeLeft:
        shape = ffi::XC_bottom_left_corner;
        break;
    case ChromeBottom | ChromeRight:
        shape = ffi::XC_bottom_right_corner;
        break;
    case ChromeTop:
        shape = ffi::XC_top_side;
        break;
    case ChromeBottom:
        shape = ffi::XC_bottom_side;
        break;
    case ChromeLeft:
        shape = ffi::XC_left_side;
        break;
    case ChromeRight:
        shape = ffi::XC_right_side;
        break;
    default:
        break;
    }
    const auto cursor = shape ? api().XCreateFontCursor(display(), shape) : control ? load_control_cursor(*control)
                                                                                    : 0;
    if (cursor) {
        api().XDefineCursor(display(), window_, cursor);
        api().XFreeCursor(display(), cursor);
    } else {
        api().XUndefineCursor(display(), window_);
    }
    applied_cursor_edges_ = edges;
    applied_control_cursor_ = control;
    api().XFlush(display());
}

auto X11Window::send_move_resize(Point root_position, long direction) -> bool {
    auto root = api().XRootWindow(display(), api().XDefaultScreen(display()));
    ffi::XEvent event {};
    event.xclient.type = ffi::ClientMessage;
    event.xclient.window = window_;
    event.xclient.message_type = move_resize_atom_;
    event.xclient.format = 32;
    event.xclient.data.l[0] = long(root_position.x);
    event.xclient.data.l[1] = long(root_position.y);
    event.xclient.data.l[2] = direction;
    event.xclient.data.l[3] = 1;
    event.xclient.data.l[4] = 1;
    auto sent =
        api().XSendEvent(display(), root, 0, ffi::SubstructureNotifyMask | ffi::SubstructureRedirectMask, &event);
    api().XFlush(display());
    return sent != 0;
}

auto X11Window::caption_at(Point position) const -> bool {
    return chrome_generation_ == revision_ + 1 && !resize_edges(position) &&
           window_chrome_role_at(chrome_regions_.as_slice(), position) == WindowChromeRole::Drag;
}

void X11Window::cancel_caption() {
    if (caption_.pending())
        chrome_pointer_ = None();
    caption_.cancel();
}

auto X11Window::ungrab_pointer(int device) -> bool {
    if (device > 0) {
        auto xi = connection_.xi_dispatch();
        if (!xi || xi->XIUngrabDevice(display(), device, ffi::CurrentTime) != ffi::Success)
            return false;
    } else {
        api().XUngrabPointer(display(), ffi::CurrentTime);
    }
    return true;
}
auto X11Window::begin_move_resize(Point root, long direction, int device) -> bool {
    return ungrab_pointer(device) && send_move_resize(root, direction);
}

auto X11Window::chrome_motion(Point position, Point root, int device, bool held) -> bool {
    if (!caption_.pending() || chrome_pointer_ != Some(device)) {
        update_chrome_cursor(resize_edges(position));
        return false;
    }
    if (!held) {
        cancel_caption();
        return false;
    }
    if (auto origin = caption_.drag(root)) {
        constexpr long move = 8;
        if (chrome_generation_ == revision_ + 1 && !chrome_regions_.is_empty() && fullscreen() != Some(true) &&
            state_.supports_move_resize())
            (void)begin_move_resize(*origin, move, device);
    }
    return true;
}

auto X11Window::chrome_button(Point position, Point root, int device, bool pressed, rstd::uint32_t time) -> bool {
    if (!pressed) {
        if (chrome_pointer_ != Some(device))
            return false;
        chrome_pointer_ = None();
        if (caption_.pending()) {
            if (caption_.release(root, time, caption_at(position))) {
                if (auto value = maximized())
                    (void)set_maximized(!*value);
            }
            return true;
        }
        // The window manager may not have acquired its grab before the release.
        constexpr long cancel = 11;
        (void)send_move_resize({}, cancel);
        return true;
    }
    chrome_pointer_ = None();
    if (decoration_policy_ == WindowDecoration::System || fullscreen() == Some(true) || pointer_grabbed_ ||
        xi_.has_implicit_pointer_capture() || !Rect { 0, 0, Scalar(width()), Scalar(height()) }.contains(position) ||
        !finite(root.x) || !finite(root.y)) {
        caption_.cancel();
        return false;
    }

    long direction;
    switch (resize_edges(position)) {
    case ChromeTop | ChromeLeft:
        direction = 0;
        break;
    case ChromeTop:
        direction = 1;
        break;
    case ChromeTop | ChromeRight:
        direction = 2;
        break;
    case ChromeRight:
        direction = 3;
        break;
    case ChromeBottom | ChromeRight:
        direction = 4;
        break;
    case ChromeBottom:
        direction = 5;
        break;
    case ChromeBottom | ChromeLeft:
        direction = 6;
        break;
    case ChromeLeft:
        direction = 7;
        break;
    default:
        if (!caption_at(position)) {
            caption_.cancel();
            return false;
        }
        caption_.press(root);
        chrome_pointer_ = Some(device);
        return true;
    }
    caption_.cancel();
    if (!state_.supports_move_resize() || !begin_move_resize(root, direction, device))
        return false;
    chrome_pointer_ = Some(device);
    return true;
}

auto X11Window::capture(bool enabled) -> NativeCaptureResult {
    if (!window_)
        return NativeCaptureResult::Failed;
    if (enabled == pointer_grabbed_)
        return NativeCaptureResult::Succeeded;
    auto display = connection_.display();
    if (enabled) {
        cancel_caption();
        if (xi_.has_implicit_pointer_capture())
            return NativeCaptureResult::Succeeded;
        auto result = api().XGrabPointer(display, window_, 1, ffi::ButtonPressMask | ffi::ButtonReleaseMask | ffi::PointerMotionMask | ffi::EnterWindowMask | ffi::LeaveWindowMask, ffi::GrabModeAsync, ffi::GrabModeAsync, 0, 0, ffi::CurrentTime);
        if (result != ffi::GrabSuccess)
            return NativeCaptureResult::Failed;
        pointer_grabbed_ = true;
    } else {
        api().XUngrabPointer(display, ffi::CurrentTime);
        api().XFlush(display);
        pointer_grabbed_ = false;
    }
    return NativeCaptureResult::Succeeded;
}

auto X11Window::set_text_input(Option<TextInputState> state) -> NativeTextInputResult {
    if (!window_)
        return state.is_some() ? NativeTextInputResult::Failed : NativeTextInputResult::Succeeded;
    if (state.is_some() && !state->valid())
        return NativeTextInputResult::Failed;
    auto next = state.is_some() ? Some(Serial(state->request.session)) : None<Serial>();
    if (text_.session() != next) {
        if (dispatch().is_err() || !window_)
            return state.is_some() ? NativeTextInputResult::Failed : NativeTextInputResult::Succeeded;
    }
    if (state) {
        const auto insets = content_insets();
        state->request.area.x += insets.left;
        state->request.area.y += insets.top;
    }
    return text_.set_state(rstd::move(state));
}

auto X11Window::dispatch(bool bounded) -> Result<empty, X11WindowError> {
    if (!window_)
        return Err(X11WindowError::State);
    auto display = connection_.display();
    unsigned clipboard_events {};
    while (api().XPending(display) > 0) {
        ffi::XEvent event {};
        api().XNextEvent(display, &event);
        if (popup_ && (*popup_)->window && popup_event(event))
            continue;
        // XIM may forward the same key later, or consume it to confirm a candidate.
        if (text_.filter(event))
            continue;
        if (event.type == ffi::GenericEvent) {
            auto &cookie = event.xcookie;
            if (xi_.enabled() && cookie.extension == xi_.opcode() && api().XGetEventData(display, &cookie)) {
                if (parent_ && cookie.evtype == ffi::XI_ButtonPress)
                    focus_embedded(rstd::uint32_t(static_cast<const ffi::XIDeviceEvent *>(cookie.data)->time));
                xi_.event(cookie.evtype, cookie.data);
                api().XFreeEventData(display, &cookie);
            }
            continue;
        }
        if (clipboard_.event(event)) {
            if (bounded && ++clipboard_events >= 8)
                break;
            continue;
        }
        if (parent_ && event.xany.window == parent_) {
            if (event.type == ffi::ConfigureNotify && event.xconfigure.width > 0 && event.xconfigure.height > 0 &&
                (unsigned(event.xconfigure.width) != width_ || unsigned(event.xconfigure.height) != height_))
                api().XResizeWindow(display, window_, unsigned(event.xconfigure.width), unsigned(event.xconfigure.height));
            continue;
        }
        if (event.xany.window != window_)
            continue;
        if (parent_ && event.type == ffi::ButtonPress)
            focus_embedded(rstd::uint32_t(event.xbutton.time));
        if (event.type == ffi::ClientMessage) {
            auto insets = content_insets();
            if (clipboard_.client_message(event, { insets.left, insets.top, Scalar(width()), Scalar(height()) }))
                continue;
        }
        if (event.type == ffi::ConfigureNotify && event.xconfigure.width > 0 && event.xconfigure.height > 0) {
            displays_.window_changed();
            auto width = rstd::uint32_t(event.xconfigure.width), height = rstd::uint32_t(event.xconfigure.height);
            if (width != width_ || height != height_) {
                width_ = width;
                height_ = height;
                ++revision_;
                update_input_region();
            }
        } else if (event.type == ffi::ClientMessage && event.xclient.message_type == protocols_ &&
                   event.xclient.format == 32 && static_cast<ffi::Atom>(event.xclient.data.l[0]) == delete_window_) {
            close_requested_ = true;
        } else if (event.type == ffi::DestroyNotify) {
            (void)capture(false);
            text_.close();
            xi_.close();
            clipboard_.close();
            clipboard_owner_.close();
            state_.close();
            displays_.close();
            window_ = 0;
            close_requested_ = true;
        } else if (event.type == ffi::UnmapNotify) {
            set_focused(false);
            pointer_grabbed_ = false;
            caption_.cancel();
            chrome_pointer_ = None();
            text_.focus(false);
            xi_.clear_contacts();
            xi_.clear_pointer_buttons();
            InputEvent input;
            input.type = EventType::WindowFocusLost;
            emit(rstd::move(input));
        } else if (event.type == ffi::FocusIn || event.type == ffi::FocusOut) {
            if (event.xfocus.mode == ffi::NotifyGrab || event.xfocus.mode == ffi::NotifyUngrab)
                continue;
            if (event.type == ffi::FocusOut && event.xfocus.detail == ffi::NotifyPointer) {
                auto queued = api().XEventsQueued(display, ffi::QueuedAfterReading);
                if (!queued) {
                    api().XSync(display, 0);
                    queued = api().XEventsQueued(display, ffi::QueuedAfterReading);
                }
                if (queued) {
                    ffi::XEvent next {};
                    api().XPeekEvent(display, &next);
                    if (next.type == ffi::FocusIn && next.xfocus.window == window_ &&
                        (next.xfocus.detail == ffi::NotifyNonlinear || next.xfocus.detail == ffi::NotifyAncestor) &&
                        next.xfocus.mode == event.xfocus.mode &&
                        next.xfocus.serial == event.xfocus.serial)
                        continue;
                }
            }
            InputEvent input;
            input.type = event.type == ffi::FocusIn ? EventType::WindowFocusGained : EventType::WindowFocusLost;
            set_focused(event.type == ffi::FocusIn);
            text_.focus(event.type == ffi::FocusIn);
            if (event.type == ffi::FocusOut) {
                cancel_caption();
                (void)capture(false);
                for (auto &key : pressed_)
                    key = false;
                xi_.clear_contacts();
                xi_.clear_pointer_buttons();
            }
            emit(rstd::move(input));
        } else if (event.type == ffi::KeyPress || event.type == ffi::KeyRelease) {
            auto code = event.xkey.keycode;
            if (code >= 256)
                continue;
            if (event.type == ffi::KeyRelease && !detectable_repeat_ &&
                api().XEventsQueued(display, ffi::QueuedAfterReading)) {
                ffi::XEvent next {};
                api().XPeekEvent(display, &next);
                if (next.type == ffi::KeyPress && next.xkey.window == window_ && next.xkey.keycode == code &&
                    next.xkey.time - event.xkey.time < 20)
                    continue;
            }
            auto sample = native_time(rstd::uint32_t(event.xkey.time));
            unsigned long symbol {};
            if (code) {
                unsigned consumed {};
                api().XkbLookupKeySym(display, code, event.xkey.state, &consumed, &symbol);
                InputEvent input;
                input.type = event.type == ffi::KeyPress ? EventType::KeyDown : EventType::KeyUp;
                input.key = key_from_symbol(symbol);
                input.modifiers = modifiers(event.xkey.state);
                input.repeat = event.type == ffi::KeyPress && pressed_[code];
                pressed_[code] = event.type == ffi::KeyPress;
                input.sample_time = sample;
                emit(rstd::move(input));
            }
            if (event.type == ffi::KeyPress) {
                bool invalid {};
                auto mods = modifiers(event.xkey.state);
                auto text =
                    text_.lookup(event.xkey, rstd::uint32_t(symbol), mods.control || mods.alt || mods.meta, invalid);
                if (invalid)
                    ++dropped_input_;
                auto session = text_.session();
                if (text.present() && session.is_some() && !mods.control && !mods.alt && !mods.meta) {
                    InputEvent typed;
                    typed.type = EventType::TextInput;
                    typed.text = rstd::move(text);
                    typed.text_session = *session;
                    typed.modifiers = mods;
                    typed.sample_time = sample;
                    emit(rstd::move(typed));
                }
            }
        } else if (event.type == ffi::MotionNotify || event.type == ffi::EnterNotify ||
                   event.type == ffi::LeaveNotify) {
            if (xi_.enabled() && event.type == ffi::MotionNotify)
                continue;
            InputEvent input;
            input.type = event.type == ffi::MotionNotify  ? EventType::PointerMove
                         : event.type == ffi::EnterNotify ? EventType::WindowPointerEnter
                                                          : EventType::WindowPointerLeave;
            if (event.type == ffi::MotionNotify) {
                input.position = { Scalar(event.xmotion.x), Scalar(event.xmotion.y) };
                if (!event.xmotion.send_event &&
                    chrome_motion(content_point(input.position), { Scalar(event.xmotion.x_root), Scalar(event.xmotion.y_root) }, 0, event.xmotion.state & ffi::Button1Mask))
                    continue;
                input.modifiers = modifiers(event.xmotion.state);
                input.sample_time = native_time(rstd::uint32_t(event.xmotion.time));
            } else {
                input.position = { Scalar(event.xcrossing.x), Scalar(event.xcrossing.y) };
                input.modifiers = modifiers(event.xcrossing.state);
                input.sample_time = native_time(rstd::uint32_t(event.xcrossing.time));
            }
            update_chrome_cursor(event.type == ffi::LeaveNotify ? 0u : resize_edges(content_point(input.position)));
            emit(rstd::move(input));
        } else if (event.type == ffi::ButtonPress || event.type == ffi::ButtonRelease) {
            if (xi_.enabled())
                continue;
            InputEvent input;
            auto button = event.xbutton.button;
            input.position = { Scalar(event.xbutton.x), Scalar(event.xbutton.y) };
            input.modifiers = modifiers(event.xbutton.state);
            if (button == 1 && !event.xbutton.send_event &&
                chrome_button(content_point(input.position), { Scalar(event.xbutton.x_root), Scalar(event.xbutton.y_root) }, 0, event.type == ffi::ButtonPress, rstd::uint32_t(event.xbutton.time)))
                continue;
            if (button >= 4 && button <= 7) {
                if (event.type == ffi::ButtonRelease)
                    continue;
                input.type = EventType::Wheel;
                input.scroll_unit = ScrollUnit::Lines;
                input.scroll_delta = button == 4   ? Point { 0, -1 }
                                     : button == 5 ? Point { 0, 1 }
                                     : button == 6 ? Point { -1, 0 }
                                                   : Point { 1, 0 };
            } else {
                input.button = button == 1   ? PointerButton::Primary
                               : button == 2 ? PointerButton::Middle
                               : button == 3 ? PointerButton::Secondary
                               : button == 8 ? PointerButton::Back
                               : button == 9 ? PointerButton::Forward
                                             : PointerButton::None;
                if (input.button == PointerButton::None)
                    continue;
                input.type = event.type == ffi::ButtonPress ? EventType::PointerDown : EventType::PointerUp;
            }
            input.sample_time = native_time(rstd::uint32_t(event.xbutton.time));
            emit(rstd::move(input));
        }
    }
    return Ok(empty {});
}

auto X11Window::synchronize() -> Result<empty, X11WindowError> {
    if (!window_)
        return Err(X11WindowError::State);
    api().XSync(connection_.display(), 0);
    return dispatch();
}

void X11Window::prepare_wait_group(Vec<ffi::pollfd> &fds, Index &timeout) {
    timeout = clipboard_owner_.wait(clipboard_.wait(timeout));
    if (has_input() || pending() || close_requested_ || displays_.pending() || state_.pending() || clipboard_owner_.pending())
        timeout = 0;
    fds.push({ fd(), ffi::POLLIN, 0 });
    fds.push({ clipboard_owner_.fd(), ffi::POLLIN, 0 });
    fds.push({ state_.fd(), ffi::POLLIN, 0 });
    fds.push({ displays_.fd(), ffi::POLLIN, 0 });
    connection_.copy_internal(poll_connections_);
    for (auto connection : poll_connections_)
        fds.push({ connection.fd, ffi::POLLIN, 0 });
}
auto X11Window::wait_for_events(Index milliseconds, int wake_fd, int runtime_fd, Serial observed_display_revision, bool &redraw)
    -> Result<empty, gpu::Error> {
    dispatch_displays();
    if (displays_.failed()) {
        displays_.close();
        redraw = true;
    }
    redraw = redraw || displays_.pending() || display_revision() != observed_display_revision;
    redraw = dispatch_state() || redraw;
    if (state_.failed()) {
        state_.close();
        redraw = true;
    }
    redraw = redraw || state_.pending();
    clipboard_owner_.dispatch();
    redraw = redraw || clipboard_owner_.pending() || pending();
    if (dispatch(true).is_err())
        return Err(gpu::Error { gpu::Stage::Surface });
    expire_clipboard();
    auto timeout_ms = clipboard_owner_.wait(clipboard_.wait(milliseconds));
    redraw = redraw || has_input() || close_requested_;

    auto &fds = pollfds_;
    fds.clear();
    fds.push({ fd(), ffi::POLLIN, 0 });
    fds.push({ wake_fd, ffi::POLLIN, 0 });
    fds.push({ runtime_fd, ffi::POLLIN, 0 });
    flush();
    connection_.copy_internal(poll_connections_);
    auto first_internal_fd = fds.len();
    for (auto item : poll_connections_)
        fds.push({ item.fd, ffi::POLLIN, 0 });

    auto append_fd = [&fds](int fd) -> Option<usize> {
        if (fd < 0)
            return None();
        auto index = fds.len();
        fds.push({ fd, ffi::POLLIN, 0 });
        return Some(index);
    };
    auto clipboard_fd = append_fd(clipboard_owner_.fd());
    auto state_fd = append_fd(state_.fd());
    auto displays_fd = append_fd(displays_.fd());

    if (!poll_window(fds.as_mut_slice().as_mut_ref(), timeout_ms, redraw))
        return Err(gpu::Error { gpu::Stage::Surface });

    if (displays_fd.is_some() && fds[*displays_fd].revents) {
        dispatch_displays();
        if ((fds[*displays_fd].revents & ffi::error) || displays_.failed()) {
            displays_.close();
            redraw = true;
        }
    }
    if (state_fd.is_some() && fds[*state_fd].revents) {
        redraw = dispatch_state() || redraw;
        if ((fds[*state_fd].revents & ffi::error) || state_.failed()) {
            state_.close();
            redraw = true;
        }
    }
    if (clipboard_fd.is_some() && fds[*clipboard_fd].revents) {
        clipboard_owner_.dispatch();
        if ((fds[*clipboard_fd].revents & ffi::error) || clipboard_owner_.failed()) {
            clipboard_.set_file_drop(false);
            clipboard_owner_.close();
        }
    }
    for (usize i {}; i < poll_connections_.len(); i += usize(1)) {
        auto entry = poll_connections_[i];
        auto ready = fds[first_internal_fd + i].revents;
        if (!ready || !connection_.current(entry))
            continue;
        if (ready & ffi::POLLNVAL)
            return Err(gpu::Error { gpu::Stage::Surface });
        if (ready & (ffi::POLLIN | ffi::disconnected)) {
            connection_.process(entry);
            redraw = true;
            if ((ready & ffi::disconnected) && connection_.current(entry))
                return Err(gpu::Error { gpu::Stage::Surface });
        }
    }
    if (dispatch(true).is_err())
        return Err(gpu::Error { gpu::Stage::Surface });
    expire_clipboard();
    return Ok(empty {});
}

auto X11Window::surface_extension() -> const char * { return VK_KHR_XLIB_SURFACE_EXTENSION_NAME; }

auto X11Window::create_surface(const vvk::Instance &instance, const WindowOwner<X11Window> &native)
    -> Result<gpu::NativeSurface, gpu::Error> {
    if (!instance)
        return Err(gpu::Error { gpu::Stage::State });
    auto create = instance.Dispatch().vkCreateXlibSurfaceKHR;
    if (!create)
        return Err(gpu::Error { gpu::Stage::Surface });
    VkXlibSurfaceCreateInfoKHR info {};
    info.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
    info.dpy = native->display();
    info.window = native->window();
    VkSurfaceKHR surface {};
    auto result = create(*instance, &info, nullptr, &surface);
    if (result != VK_SUCCESS)
        return Err(gpu::Error { gpu::Stage::Surface, result });
    return Ok(gpu::NativeSurface { surface, native.lease() });
}

void X11Window::deactivate() {
    destroy_popup();
    popup_ = None();
    (void)capture(false);
    (void)set_text_input(None());
    xi_.set_chrome_handler(nullptr);
    clipboard_.close();
    clipboard_owner_.close();
    state_.close();
    displays_.close();
}

void X11Window::close() {
    destroy_popup();
    popup_ = None();
    if (window_)
        (void)capture(false);
    text_.close();
    xi_.close();
    clipboard_.close();
    clipboard_owner_.close();
    state_.close();
    displays_.close();
    if (window_)
        api().XDestroyWindow(connection_.display(), window_);
    window_ = 0;
    parent_ = 0;
    if (colormap_)
        api().XFreeColormap(display(), colormap_);
    colormap_ = 0;
    connection_.close();
    appearance_.close();
    frame_extents_atom_ = icon_atom_ = 0;
    input_shape_ = transparent_ = constrained_ = focused_ = false;
    shadow_insets_ = {};
    *pending_transparency_.lock().unwrap() = None();
    close_requested_ = false;
    chrome_generation_ = 0;
    caption_.cancel();
    chrome_regions_.clear();
    chrome_pointer_ = None();
    chrome_cursor_edges_ = applied_cursor_edges_ = 0;
    pointer_cursor_ = None();
    applied_control_cursor_ = None();
    minimum_width_ = minimum_height_ = 0;
    input_.clear();
    native_clock_.reset();
    dropped_input_ = 0;
    for (auto &key : pressed_)
        key = false;
}
} // namespace vui::host::detail
