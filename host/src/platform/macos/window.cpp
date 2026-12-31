module;
#include "native.hpp"

module vui.host;
import :platform.macos.window;
import :desktop;
import :desktop_runtime;
using rstd::sync::atomic::Atomic;
using rstd::sync::atomic::Ordering;

namespace vui::host::detail {
using namespace rstd::prelude;

namespace {
auto now_ns() -> Serial {
    auto value = rstd::time::Instant::now().duration_since_epoch().as_nanos().to_primitive();
    return value > ~Serial {} ? ~Serial {} : Serial(value);
}
auto key(unsigned code) -> Key {
    switch (code) {
    case 0:
        return Key::A;
    case 1:
        return Key::S;
    case 2:
        return Key::D;
    case 3:
        return Key::F;
    case 4:
        return Key::H;
    case 5:
        return Key::G;
    case 6:
        return Key::Z;
    case 7:
        return Key::X;
    case 8:
        return Key::C;
    case 9:
        return Key::V;
    case 11:
        return Key::B;
    case 12:
        return Key::Q;
    case 13:
        return Key::W;
    case 14:
        return Key::E;
    case 15:
        return Key::R;
    case 16:
        return Key::Y;
    case 17:
        return Key::T;
    case 31:
        return Key::O;
    case 32:
        return Key::U;
    case 34:
        return Key::I;
    case 35:
        return Key::P;
    case 37:
        return Key::L;
    case 38:
        return Key::J;
    case 40:
        return Key::K;
    case 45:
        return Key::N;
    case 46:
        return Key::M;
    case 36:
    case 76:
        return Key::Enter;
    case 48:
        return Key::Tab;
    case 49:
        return Key::Space;
    case 51:
        return Key::Backspace;
    case 53:
        return Key::Escape;
    case 109:
        return Key::F10;
    case 110:
        return Key::Menu;
    case 115:
        return Key::Home;
    case 116:
        return Key::PageUp;
    case 117:
        return Key::Delete;
    case 119:
        return Key::End;
    case 121:
        return Key::PageDown;
    case 123:
        return Key::Left;
    case 124:
        return Key::Right;
    case 125:
        return Key::Down;
    case 126:
        return Key::Up;
    default:
        return Key::Unknown;
    }
}
auto button(int value) -> PointerButton {
    switch (value) {
    case 0:
        return PointerButton::Primary;
    case 1:
        return PointerButton::Secondary;
    case 2:
        return PointerButton::Middle;
    case 3:
        return PointerButton::Back;
    case 4:
        return PointerButton::Forward;
    default:
        return PointerButton::None;
    }
}
auto text(ffi::MacosBytes value) -> Result<TextInput, InputError> {
    if (value.size > ~Index {} || (!value.data && value.size))
        return Err(InputError::InvalidEvent);
    auto decoded = rstd::str_::from_utf8(slice<u8>::from_raw_parts(
        reinterpret_cast<const rstd::byte *>(value.data ? value.data : ""),
        usize(value.size)));
    if (decoded.is_err())
        return Err(InputError::InvalidEvent);
    return TextInput::create(decoded.unwrap());
}
auto bytes(ref<str> text) -> ffi::MacosBytes {
    return { reinterpret_cast<const char *>(text->as_bytes().as_raw_ptr()), text->len().to_primitive() };
}
auto bytes(slice<u8> data) -> ffi::MacosBytes {
    return { reinterpret_cast<const char *>(data.as_raw_ptr()), data.len().to_primitive() };
}
auto desktop_status(ffi::MacosStatus status) -> Result<empty, DesktopPortalError> {
    switch (status) {
    case ffi::MacosStatus::Success:
        return Ok(empty {});
    case ffi::MacosStatus::Busy:
        return Err(DesktopPortalError::Busy);
    case ffi::MacosStatus::InvalidArgument:
        return Err(DesktopPortalError::InvalidArgument);
    case ffi::MacosStatus::Unsupported:
        return Err(DesktopPortalError::Unsupported);
    case ffi::MacosStatus::Cancelled:
        return Err(DesktopPortalError::Cancelled);
    default:
        return Err(DesktopPortalError::Failed);
    }
}
auto menu_items(const NativeMenu &menu) -> Vec<ffi::MacosMenuItem> {
    Vec<ffi::MacosMenuItem> items;
    for (const auto &item : menu.items)
        items.push(ffi::MacosMenuItem { item.id, bytes(item.label.as_str()), item.enabled, item.checked });
    return items;
}
auto file_uris(ffi::MacosStatus status, const ffi::MacosBytes *uris, size_t count) -> FileChooserResult {
    auto checked = desktop_status(status);
    if (!checked)
        return Err(checked.unwrap_err());
    if (!uris || !count)
        return Err(DesktopPortalError::Failed);
    Vec<String> files;
    for (size_t i {}; i < count; ++i) {
        if (!uris[i].data || !uris[i].size)
            return Err(DesktopPortalError::Failed);
        auto text = rstd::str_::from_utf8(slice<u8>::from_raw_parts(
            reinterpret_cast<const rstd::byte *>(uris[i].data),
            usize(uris[i].size)));
        if (!text)
            return Err(DesktopPortalError::Failed);
        files.push(String::make(*text));
    }
    return Ok(rstd::move(files));
}
} // namespace

struct MacosWindow::Impl {
    struct Cache {
        Size logical, minimum;
        Point position;
        Vec<WindowChromeRegion> chrome_regions;
        Option<DesktopAppearance> appearance;
        Vec<DesktopEvent> desktop;
        Index pixel_width {}, pixel_height {};
        Scalar scale { 1 };
        Serial revision {}, chrome_generation {}, dropped {};
        bool ready {}, redraw {}, close_requested {}, minimized {}, suspended {}, fullscreen {}, maximized {}, tracing {};
    };
    ffi::MacosWindow *native {};
    Atomic<bool> active;
    mutable rstd::sync::Mutex<Cache> cache;
    InputQueue input;
    InputTraceSource trace;
    Serial native_clock { new_session() }, received_clock { new_session() }, display_revision {};
    Vec<DisplayInfo> previous_displays;
    Option<TextInputState> text_state;

    auto is_active() const -> bool { return active.load(Ordering::Acquire); }
    void stop_input() {
        // Serialize deactivation with input queue insertion.
        auto state = cache.lock().unwrap();
        active.store(false, Ordering::Release);
    }
    auto snapshot(bool consume) -> MacosSnapshot {
        MacosSnapshot result;
        {
            auto state = cache.lock().unwrap();
            result.logical = state->logical;
            result.scale = state->scale;
            result.pixel_width = state->pixel_width;
            result.pixel_height = state->pixel_height;
            result.revision = state->revision;
            result.dropped = state->dropped;
            result.redraw = state->redraw;
            result.close_requested = state->close_requested;
            result.minimized = state->minimized;
            result.suspended = state->suspended;
            result.desktop_ready = !state->desktop.is_empty();
            if (consume) {
                result.desktop = rstd::exchange(state->desktop, Vec<DesktopEvent> {});
                ffi::macos_deliver_screenshots(native);
                state->redraw = false;
                state->close_requested = false;
                state->dropped = 0;
            }
        }
        if (consume)
            result.input = input.take();
        return result;
    }
    auto can_request(Serial request) const -> Result<empty, DesktopPortalError> {
        if (!request)
            return Err(DesktopPortalError::InvalidArgument);
        if (!ffi::macos_on_main_thread() || !is_active())
            return Err(DesktopPortalError::Unavailable);
        auto state = cache.lock().unwrap();
        for (const auto &event : state->desktop)
            if (event.request_id() == request)
                return Err(DesktopPortalError::Busy);
        return Ok(empty {});
    }
    void enqueue(DesktopEvent event) {
        {
            auto state = cache.lock().unwrap();
            if (!is_active())
                return;
            if (event.is_Appearance()) {
                const auto &value = *event.as_Appearance().result;
                if (state->appearance && *state->appearance == value)
                    return;
                state->appearance = Some(DesktopAppearance(value));
                for (auto &other : state->desktop)
                    if (other.is_Appearance()) {
                        other = rstd::move(event);
                        return;
                    }
            }
            state->desktop.push(rstd::move(event));
        }
        (void)ffi::macos_post_empty_event();
    }
    static void appearance(void *context, ffi::MacosAppearance value) {
        DesktopAppearance result;
        result.color_scheme = value.dark ? DesktopColorScheme::Dark : DesktopColorScheme::Light;
        if (value.has_accent)
            result.accent_rgb = Some(u32(value.accent));
        result.high_contrast = Some(value.high_contrast);
        static_cast<Impl *>(context)->enqueue(DesktopEvent::Appearance(Ok(rstd::move(result))));
    }
    static void files(void *context, uint64_t request, ffi::MacosStatus status, const ffi::MacosBytes *uris,
                      size_t count) {
        static_cast<Impl *>(context)->enqueue(DesktopEvent::Files(request, file_uris(status, uris, count)));
    }
    static void opened(void *context, uint64_t request, ffi::MacosStatus status) {
        static_cast<Impl *>(context)->enqueue(DesktopEvent::Uri(request, desktop_status(status)));
    }
    static auto drop(void *context, double x, double y, const ffi::MacosBytes *uris, size_t count) -> bool {
        size_t total {};
        for (size_t i {}; i < count; ++i) {
            if (uris[i].size > 1024 * 1024 - total)
                return false;
            total += uris[i].size;
        }
        auto result = file_uris(ffi::MacosStatus::Success, uris, count);
        if (!result)
            return false;
        static_cast<Impl *>(context)->enqueue(DesktopEvent::FileDrop(Point { Scalar(x), Scalar(y) }, rstd::move(*result)));
        return true;
    }
    static void tray(void *context, uint64_t action) {
        static_cast<Impl *>(context)->enqueue(DesktopEvent::TrayAction(action));
    }
    static void menu(void *context, uint64_t request, uint64_t action) {
        static_cast<Impl *>(context)->enqueue(DesktopEvent::MenuAction(request, action));
    }
    static void shortcut(void *context, uint64_t id) {
        static_cast<Impl *>(context)->enqueue(DesktopEvent::Shortcut(id));
    }
    static void desktop(void *context, uint64_t request, const ffi::MacosDesktopUpdate &value) {
        auto emit = [&](DesktopUpdate update) {
            static_cast<Impl *>(context)->enqueue(DesktopEvent::Update(request, rstd::move(update)));
        };
        auto text = [](ffi::MacosBytes input) {
            auto data = slice<u8>::from_raw_parts(reinterpret_cast<const rstd::byte *>(input.data ? input.data : ""),
                                                  usize(input.size));
            return String::make(rstd::str_::from_utf8(data).unwrap());
        };
        switch (value.kind) {
        case ffi::MacosUpdate::Account:
            emit(DesktopUpdate::Account(text(value.value), text(value.name), String::make()));
            break;
        case ffi::MacosUpdate::Screenshot:
            emit(DesktopUpdate::Screenshot(text(value.value)));
            break;
        case ffi::MacosUpdate::Inhibited:
            emit(DesktopUpdate::Inhibited());
            break;
        case ffi::MacosUpdate::LocationStarted:
            emit(DesktopUpdate::LocationStarted());
            break;
        case ffi::MacosUpdate::Location: {
            const auto &location = value.location;
            LocationFix fix { location.latitude, location.longitude };
            fix.accuracy = Some(double(location.accuracy));
            if (location.has_altitude)
                fix.altitude = Some(double(location.altitude));
            if (location.speed >= 0)
                fix.speed = Some(double(location.speed));
            if (location.heading >= 0)
                fix.heading = Some(double(location.heading));
            if (location.timestamp_us)
                fix.timestamp_us = Some(Serial(location.timestamp_us));
            emit(DesktopUpdate::Location(rstd::move(fix)));
            break;
        }
        case ffi::MacosUpdate::Finished:
            emit(DesktopUpdate::Finished(desktop_status(value.status)));
            break;
        }
    }
    static void notification(void *context, uint64_t id, ffi::MacosStatus status) {
        static_cast<Impl *>(context)->enqueue(DesktopEvent::Service(DesktopService::Notification, id, desktop_status(status)));
    }
    void emit(InputEvent event, double timestamp = -1) {
        auto state = cache.lock().unwrap();
        if (!is_active())
            return;
        event.sample_time = finite(timestamp) && timestamp >= 0 && timestamp * 1e9 < Scalar(~Serial {})
                                ? SampleTime { native_clock, Serial(timestamp * 1e9), 1'000'000, TimeOrigin::Native }
                                : SampleTime { received_clock, now_ns(), 1, TimeOrigin::Received };
        event.coordinate_generation = state->revision + 1;
        auto lost = input.push(rstd::move(event), usize(), [&](InputEvent &queued) {
            if (state->tracing)
                queued.stamp = trace.stamp();
        });
        state->dropped += rstd::min(lost, ~Serial {} - state->dropped);
        state->redraw = true;
    }
    static void geometry(void *context, const ffi::MacosGeometry &value) {
        auto &self = *static_cast<Impl *>(context);
        auto state = self.cache.lock().unwrap();
        Size logical { value.width, value.height };
        Point position { value.x, value.y };
        if (!state->ready || state->logical != logical || state->position != position || state->scale != value.scale ||
            state->pixel_width != value.pixel_width || state->pixel_height != value.pixel_height ||
            state->minimized != value.minimized || state->suspended != value.suspended ||
            state->fullscreen != value.fullscreen) {
            state->logical = logical;
            state->position = position;
            state->scale = value.scale;
            state->pixel_width = value.pixel_width;
            state->pixel_height = value.pixel_height;
            state->minimized = value.minimized;
            state->suspended = value.suspended;
            state->fullscreen = value.fullscreen;
            ++state->revision;
            if (self.is_active())
                state->redraw = true;
        }
        if (state->maximized != value.maximized) {
            state->maximized = value.maximized;
            state->redraw |= self.is_active();
        }
        state->ready = true;
    }
    static auto can_drag(void *context, double x, double y) -> bool {
        const auto &self = *static_cast<Impl *>(context);
        auto state = self.cache.lock().unwrap();
        return self.is_active() && state->chrome_generation == state->revision + 1 &&
               window_chrome_role_at(state->chrome_regions.as_slice(), { x, y }) == WindowChromeRole::Drag;
    }
    static void event(void *context, const ffi::MacosEvent &value) {
        auto &self = *static_cast<Impl *>(context);
        using Kind = ffi::MacosEventKind;
        if (value.kind == Kind::Close || value.kind == Kind::Redraw) {
            auto state = self.cache.lock().unwrap();
            if (self.is_active()) {
                state->redraw = true;
                state->close_requested |= value.kind == Kind::Close;
            }
            return;
        }
        InputEvent result;
        switch (value.kind) {
        case Kind::Move:
            result.type = EventType::PointerMove;
            break;
        case Kind::Down:
            result.type = EventType::PointerDown;
            break;
        case Kind::Up:
            result.type = EventType::PointerUp;
            break;
        case Kind::Enter:
            result.type = EventType::WindowPointerEnter;
            break;
        case Kind::Leave:
            result.type = EventType::WindowPointerLeave;
            break;
        case Kind::Wheel:
            result.type = EventType::Wheel;
            break;
        case Kind::KeyDown:
            result.type = EventType::KeyDown;
            break;
        case Kind::KeyUp:
            result.type = EventType::KeyUp;
            break;
        case Kind::FocusGained:
            result.type = EventType::WindowFocusGained;
            break;
        case Kind::FocusLost:
            result.type = EventType::WindowFocusLost;
            break;
        default:
            return;
        }
        result.position = { value.x, value.y };
        if (value.kind == Kind::Down || value.kind == Kind::Up)
            result.button = button(value.button);
        if (value.kind == Kind::KeyDown || value.kind == Kind::KeyUp)
            result.key = key(value.keycode);
        result.modifiers = { bool(value.modifiers & 1), bool(value.modifiers & 2), bool(value.modifiers & 4), bool(value.modifiers & 8) };
        result.repeat = value.repeat;
        result.scroll_delta = { value.delta_x, value.delta_y };
        result.scroll_unit = value.precise ? ScrollUnit::Pixels : ScrollUnit::Lines;
        switch (value.phase) {
        case ffi::MacosScrollPhase::Begin:
            result.scroll_phase = ScrollPhase::Begin;
            break;
        case ffi::MacosScrollPhase::Update:
            result.scroll_phase = ScrollPhase::Update;
            break;
        case ffi::MacosScrollPhase::End:
            result.scroll_phase = ScrollPhase::End;
            break;
        default:
            break;
        }
        if (value.momentum >= 0)
            result.momentum = Some(value.momentum != 0);
        self.emit(rstd::move(result), value.timestamp);
    }
    static void transaction(void *context, const ffi::MacosTextTransaction &value) {
        auto &self = *static_cast<Impl *>(context);
        TextInputTransaction result;
        if (value.has_commit) {
            auto commit = text(value.commit);
            if (commit.is_err())
                return;
            result.commit = commit.unwrap();
        }
        if (value.has_preedit) {
            auto preedit = text(value.preedit);
            if (preedit.is_err())
                return;
            result.preedit = preedit.unwrap();
        }
        if (value.has_cursor)
            result.preedit_cursor =
                Some(TextPreeditCursor { value.anchor, value.cursor, value.cursor_visible, value.cursor_range });
        result.delete_before = value.delete_before;
        result.delete_after = value.delete_after;
        if (value.has_expected)
            result.expected_surrounding =
                Some(TextSurroundingRevision { value.expected_text, value.expected_anchor, value.expected_cursor });
        auto transaction = TextTransaction::create(rstd::move(result));
        if (transaction.is_err())
            return;
        InputEvent event;
        event.type = EventType::TextTransaction;
        event.text_session = value.session;
        event.transaction = transaction.unwrap();
        self.emit(rstd::move(event));
    }
};

MacosWindow::MacosWindow() : impl_(Box<Impl>::make()) {}
MacosWindow::~MacosWindow() {
    auto *owner = rstd::move(impl_).into_raw().as_raw_ptr();
    owner->stop_input();
    ffi::macos_destroy(owner->native, owner, [](void *context) {
        (void)Box<Impl>::from_raw(mut_ptr<Impl>::from_raw_parts(static_cast<Impl *>(context)));
    });
}
auto MacosWindow::on_main_thread() -> bool { return ffi::macos_on_main_thread(); }
auto MacosWindow::post_empty_event() -> bool { return ffi::macos_post_empty_event(); }
void MacosWindow::drain_retired() { ffi::macos_drain_retired(); }
auto MacosWindow::open(const char *title, Index width, Index height, WindowDecoration decoration) -> bool {
    if (!on_main_thread() || impl_->native || !title || !width || !height || width > 32768 || height > 32768)
        return false;
    impl_.get()->active.store(true, Ordering::Release);
    auto native_decoration = ffi::MacosDecoration::System;
    if (decoration == WindowDecoration::Client)
        native_decoration = ffi::MacosDecoration::Client;
    else if (decoration == WindowDecoration::Frameless)
        native_decoration = ffi::MacosDecoration::Frameless;
    ffi::MacosCallbacks callbacks {
        Impl::event,
        Impl::geometry,
        Impl::transaction,
        Impl::can_drag,
        [](const void *context) {
            return static_cast<const Impl *>(context)->is_active();
        },
        Impl::appearance,
        Impl::files,
        Impl::opened,
        Impl::drop,
        Impl::tray,
        Impl::menu,
        Impl::shortcut,
        Impl::desktop,
        Impl::notification
    };
    impl_.get()->native = ffi::macos_open(title, width, height, native_decoration, impl_.get(), callbacks);
    if (!impl_->native) {
        auto state = impl_->cache.lock().unwrap();
        impl_.get()->active.store(false, Ordering::Release);
        state->ready = false;
        impl_.get()->input.clear();
        return false;
    }
    return alive();
}
void MacosWindow::deactivate() {
    impl_.get()->stop_input();
    ffi::macos_deactivate(impl_->native);
    if (on_main_thread()) {
        impl_.get()->text_state = None();
        impl_.get()->input.clear();
    }
}
auto MacosWindow::alive() const -> bool {
    auto state = impl_->cache.lock().unwrap();
    return state->ready;
}
auto MacosWindow::pump(Index milliseconds, slice<int> runtime_fds) -> bool {
    return ffi::macos_pump(milliseconds, runtime_fds.as_raw_ptr(), runtime_fds.len().to_primitive());
}
auto MacosWindow::synchronize() -> bool { return ffi::macos_synchronize(impl_->native); }
auto MacosWindow::snapshot() -> MacosSnapshot { return impl_.get()->snapshot(true); }
auto MacosWindow::view() const -> MacosSnapshot { return impl_.get()->snapshot(false); }
void MacosWindow::tracing(bool enabled) {
    auto state = impl_->cache.lock().unwrap();
    state->tracing = enabled;
}
auto MacosWindow::metal_layer() const -> const void * { return ffi::macos_metal_layer(impl_->native); }
auto MacosWindow::resize(Index width, Index height) -> bool { return ffi::macos_resize(impl_->native, width, height); }
auto MacosWindow::set_minimum_size(Index width, Index height) -> bool {
    if (!ffi::macos_set_minimum_size(impl_->native, width, height))
        return false;
    auto state = impl_->cache.lock().unwrap();
    state->minimum = { Scalar(width), Scalar(height) };
    return true;
}
auto MacosWindow::minimum_size() const -> Size {
    auto state = impl_->cache.lock().unwrap();
    return state->minimum;
}
auto MacosWindow::position() const -> Option<Point> {
    auto state = impl_->cache.lock().unwrap();
    return state->ready ? Some(state->position) : None<Point>();
}
auto MacosWindow::set_position(Point position) -> bool {
    return ffi::macos_set_position(impl_->native, position.x, position.y);
}
auto MacosWindow::fullscreen() const -> bool {
    auto state = impl_->cache.lock().unwrap();
    return state->fullscreen;
}
auto MacosWindow::set_fullscreen(bool enabled) -> bool { return ffi::macos_set_fullscreen(impl_->native, enabled); }
auto MacosWindow::set_chrome_regions(slice<WindowChromeRegion> regions, Serial generation)
    -> Result<empty, WindowActionError> {
    if (!on_main_thread() || !alive())
        return Err(WindowActionError::Unavailable);
    if (!valid_window_chrome_regions(regions))
        return Err(WindowActionError::Failed);
    auto state = impl_->cache.lock().unwrap();
    if (!generation || generation > state->revision + 1)
        return Err(WindowActionError::Failed);
    if (generation < state->revision + 1)
        return Ok(empty {});
    state->chrome_regions = Vec<WindowChromeRegion>::from(regions);
    state->chrome_generation = generation;
    return Ok(empty {});
}
auto MacosWindow::maximized() const -> bool {
    auto state = impl_->cache.lock().unwrap();
    return state->maximized;
}
auto MacosWindow::set_maximized(bool enabled) -> bool { return ffi::macos_set_maximized(impl_->native, enabled); }
auto MacosWindow::minimize() -> bool { return ffi::macos_minimize(impl_->native); }
auto MacosWindow::restore() -> bool { return ffi::macos_restore(impl_->native); }
auto MacosWindow::displays() const -> DisplaySnapshot {
    if (!on_main_thread() || !impl_->native)
        return {};
    DisplaySnapshot result;
    if (!ffi::macos_displays(impl_->native, &result, [](void *context, const ffi::MacosDisplay &value) {
            DisplayInfo info;
            info.id = value.id;
            info.bounds = Some(Rect { value.x, value.y, value.width, value.height });
            info.usable_bounds = Some(Rect { value.usable_x, value.usable_y, value.usable_width, value.usable_height });
            info.pixel_size = Some(PixelSize { value.pixel_width, value.pixel_height });
            if (finite(value.refresh_hz) && value.refresh_hz > 0)
                info.refresh_hz = Some(Scalar(value.refresh_hz));
            static_cast<DisplaySnapshot *>(context)->outputs.push(rstd::move(info));
        }))
        return {};
    bool same = impl_->previous_displays.len() == result.outputs.len();
    if (same)
        for (usize i {}; i < result.outputs.len(); ++i)
            same &= impl_->previous_displays[i] == result.outputs[i];
    if (!same || !impl_->display_revision) {
        ++impl_.get()->display_revision;
        impl_.get()->previous_displays = Vec<DisplayInfo>::from(result.outputs.as_slice());
    }
    result.status = result.outputs.is_empty() ? DisplayStatus::Unavailable : DisplayStatus::Available;
    result.revision = impl_->display_revision;
    return result;
}
auto MacosWindow::set_text_input(Option<TextInputState> state) -> NativeTextInputResult {
    if (!on_main_thread() || !alive() || (state.is_some() && !state->valid()))
        return NativeTextInputResult::Failed;
    ffi::MacosTextState native;
    native.reset =
        state.is_none() || impl_->text_state.is_none() ||
        state->request.session != impl_->text_state->request.session ||
        (state->change_cause == TextChangeCause::Other && state->surrounding != impl_->text_state->surrounding);
    if (state.is_some()) {
        native.enabled = true;
        native.session = state->request.session;
        auto area = state->request.area;
        native.x = area.x;
        native.y = area.y;
        native.width = area.width;
        native.height = area.height;
        native.surrounding_present = state->surrounding.present();
        if (native.surrounding_present) {
            native.surrounding = bytes(state->surrounding.text.text());
            native.text = state->surrounding.text.identity();
            native.anchor = state->surrounding.anchor;
            native.cursor = state->surrounding.cursor;
        }
    }
    if (!ffi::macos_set_text_input(impl_->native, native))
        return NativeTextInputResult::Failed;
    impl_.get()->text_state = rstd::move(state);
    return NativeTextInputResult::Succeeded;
}
auto MacosWindow::request_clipboard(Serial) -> Result<empty, ClipboardError> {
    return Err(alive() ? ClipboardError::Unsupported : ClipboardError::Unavailable);
}
auto MacosWindow::request_clipboard_write(Serial, Serial, ref<str>) -> Result<empty, ClipboardError> {
    return Err(alive() ? ClipboardError::Unsupported : ClipboardError::Unavailable);
}
auto MacosWindow::write_clipboard(ref<str> text) -> Result<empty, ClipboardError> {
    if (!on_main_thread() || !alive())
        return Err(ClipboardError::Unavailable);
    return ffi::macos_write_clipboard(impl_->native, bytes(text)) ? Result<empty, ClipboardError>(Ok(empty {}))
                                                                  : Err(ClipboardError::Failed);
}
auto MacosWindow::watch_appearance() -> Result<empty, DesktopPortalError> {
    if (!on_main_thread() || !impl_->is_active())
        return Err(DesktopPortalError::Unavailable);
    ffi::macos_watch_appearance(impl_->native);
    return Ok(empty {});
}
auto MacosWindow::choose_files(Serial request, const FileChooserOptions &options) -> Result<empty, DesktopPortalError> {
    if (auto ready = impl_->can_request(request); !ready)
        return ready;
    if (auto valid = validate_file_chooser(options); !valid)
        return valid;
    Vec<ffi::MacosFilter> filters;
    Vec<ffi::MacosPattern> patterns;
    for (const auto &filter : options.filters) {
        filters.push(ffi::MacosFilter { bytes(filter.label.as_str()), filter.patterns.len().to_primitive() });
        for (const auto &pattern : filter.patterns)
            patterns.push(ffi::MacosPattern { bytes(pattern.pattern.as_str()),
                                              pattern.kind == FileChooserFilterKind::MimeType });
    }
    return desktop_status(ffi::macos_choose_files(impl_->native, request, { options.mode == FileChooserMode::Save, options.mode == FileChooserMode::Directory, options.multiple, bytes(options.title.as_str()), bytes(options.accept_label.as_str()), bytes(options.current_name.as_str()), bytes(options.current_folder.as_slice()), filters.as_slice().as_raw_ptr(), filters.len().to_primitive(), patterns.as_slice().as_raw_ptr() }));
}
auto MacosWindow::open_uri(Serial request, const OpenUriOptions &options) -> Result<empty, DesktopPortalError> {
    if (auto ready = impl_->can_request(request); !ready)
        return ready;
    if (auto valid = validate_open_uri(options); !valid)
        return valid;
    if (options.ask)
        return Err(DesktopPortalError::Unsupported);
    return desktop_status(ffi::macos_open_item(impl_->native, request, ffi::MacosOpen::Uri, bytes(options.uri.as_str())));
}
auto MacosWindow::open_path(Serial request, DesktopPathAction action, ref<rstd::path::Path> path)
    -> Result<empty, DesktopPortalError> {
    if (auto ready = impl_->can_request(request); !ready)
        return ready;
    if (auto valid = validate_local_path(path); !valid)
        return valid;
    auto kind = action == DesktopPathAction::Folder   ? ffi::MacosOpen::Folder
                : action == DesktopPathAction::Reveal ? ffi::MacosOpen::Reveal
                                                      : ffi::MacosOpen::File;
    return desktop_status(ffi::macos_open_item(impl_->native, request, kind, bytes(path.as_os_str().as_encoded_bytes())));
}
auto MacosWindow::set_file_drop(bool enabled) -> Result<empty, DesktopPortalError> {
    if (!on_main_thread() || !impl_->is_active())
        return Err(DesktopPortalError::Unavailable);
    ffi::macos_set_file_drop(impl_->native, enabled);
    return Ok(empty {});
}
auto MacosWindow::set_system_tray(const TrayOptions &options) -> Result<empty, DesktopPortalError> {
    if (!on_main_thread() || !impl_->is_active())
        return Err(DesktopPortalError::Unavailable);
    if (auto valid = validate_tray(options); !valid)
        return valid;
    auto items = menu_items(options.menu);
    return desktop_status(ffi::macos_set_tray(impl_->native, bytes(options.title.as_str()), bytes(options.icon_name.as_str()), { items.as_slice().as_raw_ptr(), items.len().to_primitive() }));
}
auto MacosWindow::remove_system_tray() -> Result<empty, DesktopPortalError> {
    if (!on_main_thread() || !impl_->is_active())
        return Err(DesktopPortalError::Unavailable);
    ffi::macos_remove_tray(impl_->native);
    return Ok(empty {});
}
auto MacosWindow::show_native_menu(Serial request, Point position, const NativeMenu &menu) -> Result<empty, DesktopPortalError> {
    if (auto valid = impl_->can_request(request); !valid)
        return valid;
    if (auto valid = validate_menu(request, position, menu); !valid)
        return valid;
    auto items = menu_items(menu);
    return desktop_status(ffi::macos_show_menu(impl_->native, request, position.x, position.y, { items.as_slice().as_raw_ptr(), items.len().to_primitive() }));
}
auto MacosWindow::register_global_shortcut(Serial id, const GlobalShortcut &shortcut) -> Result<empty, DesktopPortalError> {
    if (!on_main_thread() || !impl_->is_active())
        return Err(DesktopPortalError::Unavailable);
    if (auto valid = validate_shortcut(id, shortcut); !valid)
        return valid;
    const auto &mods = shortcut.modifiers;
    for (unsigned code {}; code < 128; ++code)
        if (key(code) == shortcut.key)
            return desktop_status(ffi::macos_register_shortcut(impl_->native, id, code, mods.shift, mods.control, mods.alt, mods.meta));
    return Err(DesktopPortalError::Unsupported);
}
auto MacosWindow::unregister_global_shortcut(Serial id) -> Result<empty, DesktopPortalError> {
    if (!on_main_thread() || !impl_->is_active())
        return Err(DesktopPortalError::Unavailable);
    if (!id)
        return Err(DesktopPortalError::InvalidArgument);
    return desktop_status(ffi::macos_unregister_shortcut(impl_->native, id));
}
auto DesktopShell::notify(Serial id, const DesktopNotification &notification) -> DesktopResult {
    if (auto valid = validate_notification(id, notification); !valid)
        return valid;
    for (const auto &event : notices)
        if (event.is_Service() && event.as_Service().service == DesktopService::Notification && event.as_Service().id == id)
            return Err(DesktopError::Busy);
    auto completed = [](void *context, uint64_t id, ffi::MacosStatus status) {
        auto &shell = *static_cast<DesktopShell *>(context);
        shell.notices.push(DesktopEvent::Service(DesktopService::Notification, id, desktop_status(status)));
        if (auto window = shell.target())
            if (auto wake = window->event_waker())
                (void)wake->request();
    };
    return desktop_status(notifications.send(this, completed, id, bytes(notification.title.as_str()), bytes(notification.body.as_str())));
}
auto DesktopShell::withdraw(Serial id) -> DesktopResult {
    if (!id)
        return Err(DesktopError::InvalidArgument);
    return desktop_status(notifications.remove(id));
}
auto MacosWindow::show_notification(Serial id, const DesktopNotification &notification) -> Result<empty, DesktopPortalError> {
    if (!on_main_thread() || !impl_->is_active())
        return Err(DesktopPortalError::Unavailable);
    if (auto valid = validate_notification(id, notification); !valid)
        return valid;
    {
        auto state = impl_->cache.lock().unwrap();
        for (const auto &event : state->desktop)
            if (event.is_Service() && event.as_Service().service == DesktopService::Notification && event.as_Service().id == id)
                return Err(DesktopPortalError::Busy);
    }
    return desktop_status(ffi::macos_notify(impl_->native, id, bytes(notification.title.as_str()), bytes(notification.body.as_str())));
}
auto MacosWindow::desktop_capabilities() const -> DesktopCapabilities {
    if (!on_main_thread() || !impl_->is_active())
        return {};
    auto native = ffi::macos_capabilities();
    return { .notification_removal = native.notifications,
             .screenshot = native.screenshot,
             .print_pdf = native.print_pdf,
             .print_pdf_file = native.print_pdf,
             .account = true,
             .camera = native.camera,
             .microphone = native.microphone,
             .location = native.location,
             .inhibit_flags = DesktopInhibit::Suspend | DesktopInhibit::Idle,
             .async_notification = true,
             .notifications = native.notifications };
}
auto MacosWindow::submit_desktop(Serial request, const DesktopAction &action) -> DesktopResult {
    if (auto ready = impl_->can_request(request); !ready)
        return ready;
    auto *window = impl_->native;
    if (action.is_Account())
        return desktop_status(ffi::macos_account(window, request));
    if (action.is_Inhibit()) {
        const auto &data = action.as_Inhibit();
        return desktop_status(ffi::macos_inhibit(window, request, data.flags & DesktopInhibit::Suspend, data.flags & DesktopInhibit::Idle, bytes(data.reason.as_str())));
    }
    if (action.is_Screenshot())
        return desktop_status(ffi::macos_screenshot(window, request));
    if (action.is_Print()) {
        const auto &data = action.as_Print();
        return desktop_status(ffi::macos_print(window, request, bytes(data.title.as_str()), bytes(data.pdf.as_slice())));
    }
    if (action.is_PrintFile()) {
        const auto &data = action.as_PrintFile();
        auto file = open_pdf_file(data.path.as_path());
        if (!file)
            return Err(file.unwrap_err());
        return desktop_status(ffi::macos_print(window, request, bytes(data.title.as_str()), {}, file->as_raw_fd()));
    }
    if (action.is_Device()) {
        const auto device = action.as_Device().device;
        return desktop_status(ffi::macos_device(window, request, device == DesktopDevice::Camera));
    }
    if (action.is_Location()) {
        const auto &options = action.as_Location().options;
        return desktop_status(ffi::macos_location(window, request, options.accuracy, options.distance, options.seconds));
    }
    return Err(DesktopPortalError::Unsupported);
}
auto MacosWindow::remove_notification(Serial id) -> DesktopResult {
    if (!id)
        return Err(DesktopPortalError::InvalidArgument);
    if (!on_main_thread() || !impl_->is_active())
        return Err(DesktopPortalError::Unavailable);
    return desktop_status(ffi::macos_remove_notification(impl_->native, id));
}
auto MacosWindow::cancel_desktop_request(Serial request) -> bool {
    return request && on_main_thread() && impl_->is_active() && ffi::macos_cancel_request(impl_->native, request);
}
} // namespace vui::host::detail
