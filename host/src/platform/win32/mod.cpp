module vui.host;
import vvk;
import :window;
import :desktop;
import :platform.win32.desktop;
import :platform.win32;
import :platform.win32.ffi;
import :platform.win32.signal;
using namespace rstd::prelude;

namespace vui::host {
namespace {
struct WakeState {
    detail::Win32Signal signal;
    struct State : WakeStats {
        detail::WindowWake reason {};
    };
    rstd::sync::Mutex<State> stats;
    explicit WakeState(ffi::HANDLE value) : signal(value) {}
    auto request(detail::WindowWake reason = detail::WindowWake::Redraw) const -> FrameWakeResult {
        auto guard = stats.lock().unwrap();
        if (guard->closed)
            return FrameWakeResult::Closed;
        if (reason > guard->reason)
            guard->reason = reason;
        if (guard->pending) {
            ++guard->coalesced;
            return FrameWakeResult::Coalesced;
        }
        if (!signal.notify()) {
            ++guard->failed;
            return FrameWakeResult::Failed;
        }
        guard->pending = true;
        ++guard->queued;
        return FrameWakeResult::Queued;
    }
    auto take(detail::WindowWake &reason) const -> bool {
        auto guard = stats.lock().unwrap();
        if (!guard->pending)
            return false;
        if (!ffi::ResetEvent(signal.event))
            return false;
        guard->pending = false;
        const auto pending = rstd::exchange(guard->reason, detail::WindowWake::None);
        if (pending > reason)
            reason = pending;
        return true;
    }
    void close() const {
        auto guard = stats.lock().unwrap();
        guard->closed = true;
        guard->pending = false;
    }
    auto snapshot() const -> WakeStats {
        auto guard = stats.lock().unwrap();
        return *guard;
    }
};
template <class T>
struct NativeLease {
    rstd::sync::Arc<T> native;
    explicit NativeLease(rstd::sync::Arc<T> value) : native(rstd::move(value)) {}
};
auto extension(const char *name) -> vrento::vulkan::Extension {
    return { true, rstd::ffi::CStr::from_ptr(name).to_str().unwrap() };
}
}

struct Window::Impl {
    Option<rstd::sync::Arc<detail::Win32Window>> native;
    Option<rstd::sync::Arc<WakeState>> wake;
    Serial observed_revision {};
    bool trace_input {};
};

Window::Window() : impl_(Box<Impl>::make()) {}
Window::~Window() { close(); }

auto Window::open(const char *title, Index width, Index height, WindowBackend backend, WindowDecoration decoration,
                  ClientShadow shadow, Scalar client_corner_radius, WindowTransparency transparency, const char *,
                  WindowIcon, bool)
    -> Result<empty, OpenError> {
    if (embed_parent_ || impl_->native.is_some() || !title || !width || !height || width > 32768 || height > 32768 ||
        (backend != WindowBackend::Automatic && backend != WindowBackend::Win32) ||
        unsigned(decoration) > unsigned(WindowDecoration::Frameless) ||
        unsigned(transparency) > unsigned(WindowTransparency::Transparent) ||
        unsigned(shadow) > unsigned(ClientShadow::None) || !detail::valid_client_corner_radius(client_corner_radius))
        return Err(OpenError { OpenStage::State, backend });
    auto event = ffi::CreateEventW(nullptr, true, false, nullptr);
    if (!event)
        return Err(OpenError { OpenStage::Wake, backend });
    auto wake = rstd::sync::Arc<WakeState>::make(event);
    auto native = rstd::sync::Arc<detail::Win32Window>::make();
    auto mutable_native = native.get_mut().unwrap();
    mutable_native->tracing(impl_->trace_input);
    if (!mutable_native->open(title, width, height, decoration, client_corner_radius, transparency == WindowTransparency::Transparent))
        return Err(OpenError { OpenStage::Window, WindowBackend::Win32 });
    impl_->native = Some(rstd::move(native));
    impl_->wake = Some(rstd::move(wake));
    desktop_closed_ = false;
    impl_->observed_revision = 0;
    return Ok(empty {});
}
void Window::close() {
    close_desktop();
    if (impl_->wake.is_some())
        (*impl_->wake)->close();
    if (impl_->native.is_some())
        (void)(*impl_->native)->deactivate();
    impl_->wake = None();
    impl_->native = None();
}
auto Window::backend() const -> WindowBackend {
    return impl_->native.is_some() ? WindowBackend::Win32 : WindowBackend::Automatic;
}
auto Window::decoration() const -> Option<WindowDecoration> {
    return configured() ? Some((*impl_->native)->decoration()) : None<WindowDecoration>();
}
auto Window::set_chrome_regions(slice<WindowChromeRegion> regions, Serial generation)
    -> Result<empty, WindowActionError> {
    if (!configured())
        return Err(WindowActionError::Unavailable);
    if ((*impl_->native)->decoration() == WindowDecoration::System)
        return Err(WindowActionError::Unsupported);
    return (*impl_->native)->set_chrome_regions(regions, generation);
}
auto Window::configured() const -> bool {
    return impl_->native.is_some() && (*impl_->native)->alive() && (*impl_->native)->handle();
}
auto Window::actual_transparency() const -> Option<WindowTransparency> {
    return configured() ? (*impl_->native)->actual_transparency() : None<WindowTransparency>();
}
auto Window::synchronize() -> Result<empty, gpu::Error> {
    return configured() && (*impl_->native)->synchronize() ? Result<empty, gpu::Error>(Ok(empty {}))
                                                           : Err(gpu::Error { gpu::Stage::State });
}
auto Window::make_waker(detail::WindowWake reason) const -> Option<FrameWaker> {
    if (impl_->wake.is_none())
        return None();
    return Some(FrameWaker::make([state = impl_->wake->clone(), reason] {
        return state->request(reason);
    }));
}
auto Window::wake_stats() const -> WakeStats {
    return impl_->wake.is_some() ? (*impl_->wake)->snapshot() : WakeStats { 0, 0, 0, false, true };
}
auto Window::request_frame_signal() -> Result<Serial, FrameSignalError> {
    return Err(configured() ? FrameSignalError::Unsupported : FrameSignalError::Unavailable);
}
auto Window::frame_signal(Serial) const -> Option<bool> { return None(); }
auto Window::cancel_frame_signal(Serial) -> bool { return false; }
void Window::set_input_tracing(bool enabled) {
    impl_->trace_input = enabled;
    if (impl_->native.is_some())
        (*impl_->native)->tracing(enabled);
}
auto Window::capture(PointerKind kind, bool enabled) -> NativeCaptureResult {
    if (kind != PointerKind::Mouse)
        return NativeCaptureResult::Unsupported;
    if (impl_->native.is_none())
        return NativeCaptureResult::Failed;
    return (*impl_->native)->capture(enabled) ? NativeCaptureResult::Succeeded : NativeCaptureResult::Failed;
}
auto Window::set_text_input(Option<TextInputState> value) -> NativeTextInputResult {
    if (value.is_some() && !value->valid())
        return NativeTextInputResult::Failed;
    if (impl_->native.is_none())
        return value.is_none() ? NativeTextInputResult::Succeeded : NativeTextInputResult::Failed;
    return (*impl_->native)->set_text_input(rstd::move(value));
}
auto Window::request_clipboard(Serial, ClipboardRead) -> Result<empty, ClipboardError> {
    return Err(configured() ? ClipboardError::Unsupported : ClipboardError::Unavailable);
}
auto Window::request_clipboard_write(Serial, Serial, ref<str>) -> Result<empty, ClipboardError> {
    return Err(configured() ? ClipboardError::Unsupported : ClipboardError::Unavailable);
}
auto Window::write_clipboard(ref<str>) -> Result<empty, ClipboardError> {
    return Err(configured() ? ClipboardError::Unsupported : ClipboardError::Unavailable);
}
auto Window::watch_desktop_appearance() -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->desktop().watch_appearance();
}
auto Window::set_file_drop(bool enabled) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->run_desktop([&](detail::Win32Desktop &desktop) {
        return desktop.set_file_drop(enabled);
    });
}
auto Window::set_system_tray(TrayOptions options) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->run_desktop([&](detail::Win32Desktop &desktop) {
        return desktop.set_tray(rstd::move(options));
    });
}
auto Window::remove_system_tray() -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->run_desktop([&](detail::Win32Desktop &desktop) {
        return desktop.remove_tray();
    });
}
auto Window::show_native_menu(Serial request, Point position, const NativeMenu &menu) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->desktop().show_menu(request, position, menu);
}
auto Window::register_global_shortcut(Serial id, GlobalShortcut shortcut) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->run_desktop([&](detail::Win32Desktop &desktop) {
        return desktop.register_shortcut(id, shortcut);
    });
}
auto Window::unregister_global_shortcut(Serial id) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->run_desktop([&](detail::Win32Desktop &desktop) {
        return desktop.unregister_shortcut(id);
    });
}
auto Window::show_notification(Serial id, DesktopNotification notification) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->run_desktop([&](detail::Win32Desktop &desktop) {
        return desktop.notify(id, notification);
    });
}
auto Window::desktop_capabilities() const -> DesktopCapabilities {
    return {
        .notification_removal = true,
        .screenshot = true,
        .print_pdf_file = true,
        .account = true,
        .location = true,
        .inhibit_flags = DesktopInhibit::Suspend | DesktopInhibit::Idle,
        .notifications = true,
    };
}
auto Window::remove_notification(Serial id) -> DesktopResult {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->run_desktop([&](detail::Win32Desktop &desktop) {
        return desktop.remove_notification(id);
    });
}
auto Window::submit_desktop(Serial request, DesktopAction action) -> DesktopResult {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->desktop().submit(request, rstd::move(action));
}
auto Window::request_file_chooser(Serial request, FileChooserOptions options) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->desktop().choose_files(request, rstd::move(options));
}
auto Window::request_open_uri(Serial request, OpenUriOptions options) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->desktop().open_uri(request, rstd::move(options));
}
auto Window::request_open_file(Serial request, rstd::path::PathBuf path) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->desktop().open_path(request, detail::DesktopPathAction::File, rstd::move(path));
}
auto Window::request_open_folder(Serial request, rstd::path::PathBuf path) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->desktop().open_path(request, detail::DesktopPathAction::Folder, rstd::move(path));
}
auto Window::request_reveal_item(Serial request, rstd::path::PathBuf path) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->desktop().open_path(request, detail::DesktopPathAction::Reveal, rstd::move(path));
}
auto Window::cancel_desktop_request(Serial request) -> bool {
    return configured() && (*impl_->native)->desktop().cancel(request);
}
auto Window::resize(Index width, Index height) -> Result<empty, gpu::Error> {
    if (impl_->native.is_none() || !width || !height || width > 32768 || height > 32768 ||
        !(*impl_->native)->resize(int(width), int(height)))
        return Err(gpu::Error { gpu::Stage::State });
    return Ok(empty {});
}
auto Window::logical_size() const -> Option<Size> {
    if (impl_->native.is_none())
        return None();
    auto value = (*impl_->native)->view();
    auto scale = Scalar(96) / Scalar(value.dpi);
    return Some(Size { Scalar(value.width) * scale, Scalar(value.height) * scale });
}
auto Window::set_minimum_size(Index width, Index height) -> Result<empty, gpu::Error> {
    if (impl_->native.is_none() || width > 32768 || height > 32768 ||
        !(*impl_->native)->set_minimum_size(int(width), int(height)))
        return Err(gpu::Error { gpu::Stage::State });
    return Ok(empty {});
}
auto Window::minimum_size() const -> Option<Size> {
    return impl_->native.is_some() ? Some((*impl_->native)->minimum_size()) : None<Size>();
}
auto Window::position() const -> Option<Point> { return None(); }
auto Window::set_position(Point) -> WindowPositionResult {
    return configured() ? WindowPositionResult::Unsupported : WindowPositionResult::Failed;
}
auto Window::mode() const -> Option<WindowMode> {
    if (!configured())
        return None();
    return Some((*impl_->native)->fullscreen() ? WindowMode::Fullscreen : WindowMode::Windowed);
}
auto Window::set_mode(WindowMode mode) -> Result<empty, WindowModeError> {
    if (unsigned(mode) > unsigned(WindowMode::Fullscreen))
        return Err(WindowModeError::InvalidValue);
    if (!configured())
        return Err(WindowModeError::Unavailable);
    return (*impl_->native)->set_fullscreen(mode == WindowMode::Fullscreen)
               ? Result<empty, WindowModeError>(Ok(empty {}))
               : Err(WindowModeError::Failed);
}
auto Window::minimized() const -> Option<bool> {
    return impl_->native.is_some() ? Some(bool((*impl_->native)->view().minimized)) : None<bool>();
}
auto Window::suspended() const -> Option<bool> { return minimized(); }
auto Window::minimize() -> Result<empty, WindowActionError> {
    if (impl_->native.is_none())
        return Err(WindowActionError::Unavailable);
    return (*impl_->native)->minimize() ? Result<empty, WindowActionError>(Ok(empty {}))
                                        : Err(WindowActionError::Failed);
}
auto Window::restore() -> Result<empty, WindowActionError> {
    if (impl_->native.is_none())
        return Err(WindowActionError::Unavailable);
    return (*impl_->native)->restore() ? Result<empty, WindowActionError>(Ok(empty {})) : Err(WindowActionError::Failed);
}
auto Window::request_activation(ref<str>) -> Result<empty, WindowActionError> {
    return Err(configured() ? WindowActionError::Unsupported : WindowActionError::Unavailable);
}
auto Window::capabilities() const -> WindowCapabilities { return {}; }
auto Window::maximized() const -> Option<bool> {
    return configured() ? Some((*impl_->native)->view().maximized) : None<bool>();
}
auto Window::set_maximized(bool enabled) -> Result<empty, WindowActionError> {
    if (!configured())
        return Err(WindowActionError::Unavailable);
    if ((*impl_->native)->fullscreen())
        return Err(WindowActionError::Unsupported);
    return (*impl_->native)->set_maximized(enabled) ? Result<empty, WindowActionError>(Ok(empty {}))
                                                    : Err(WindowActionError::Failed);
}
auto Window::displays() const -> DisplaySnapshot {
    return { configured() ? DisplayStatus::Unsupported : DisplayStatus::Unavailable };
}
auto Window::wait_any(slice<WindowWait> windows, Index timeout) -> Result<empty, gpu::Error> {
    if (!detail::validate_window_wait(windows))
        return Err(gpu::Error { gpu::Stage::State });
    UiSession *runtime {};
    auto sources = Vec<detail::Win32Signal::Source>::with_capacity(windows.len());
    timeout = rstd::min(timeout, Index(0xfffffffeu));
    for (const auto &target : windows) {
        if (!target.window->impl_->native || !target.window->impl_->wake)
            return Err(gpu::Error { gpu::Stage::State });
        const auto &window = *target.window->impl_;
        const auto &native = **window.native;
        if (!native.alive())
            timeout = 0;
        sources.push({ native.changed_signal(), (**window.wake).signal, native.thread_handle() });
        if (target.session) {
            auto turn = target.session->local_wait();
            if (turn.immediate)
                timeout = 0;
            if (turn.active) {
                // Each current-thread runtime owns a separate IOCP. Only one can park this thread.
                if (runtime && runtime != target.session)
                    timeout = rstd::min(timeout, Index(8));
                else
                    runtime = target.session;
            }
        }
    }
    if (!timeout)
        return Ok(empty {});
    auto interrupt = runtime ? runtime->local_waker() : None<FrameWaker>();
    auto park = [&] {
        return runtime->park_local(rstd::time::Duration::from_millis(u64(timeout))).is_ok();
    };
    if (!detail::Win32Signal::wait_any(sources.as_slice(), timeout, rstd::move(interrupt), park))
        return Err(gpu::Error { gpu::Stage::Surface });
    return Ok(empty {});
}
auto Window::wait(Index milliseconds) -> Result<WindowEvents, gpu::Error> {
    return wait(milliseconds, nullptr);
}
auto Window::wait(Index milliseconds, UiSession *session) -> Result<WindowEvents, gpu::Error> {
    if (impl_->native.is_none() || impl_->wake.is_none())
        return Err(gpu::Error { gpu::Stage::State });
    auto &native = **impl_->native;
    auto &wake = **impl_->wake;
    if (!native.alive())
        return Err(gpu::Error { gpu::Stage::Surface });
    detail::WindowWake reason {};
    bool woke = wake.take(reason);
    auto before = native.view();
    if (milliseconds && !woke && !before.redraw && before.revision == impl_->observed_revision) {
        auto timeout = milliseconds > 0xfffffffeu ? 0xfffffffeu : milliseconds;
        auto interrupt = session && timeout ? session->local_waker() : None<FrameWaker>();
        auto park = [&] {
            return session->park_local(rstd::time::Duration::from_millis(u64(timeout))).is_ok();
        };
        if (!detail::Win32Signal::wait(native.changed_signal(), wake.signal, native.thread_handle(), timeout, interrupt, park))
            return Err(gpu::Error { gpu::Stage::Surface });
    }
    (void)wake.take(reason);
    auto value = native.snapshot();
    bool redraw = reason == detail::WindowWake::Redraw || value.redraw || value.revision != impl_->observed_revision;
    impl_->observed_revision = value.revision;
    auto scale = Scalar(value.dpi) / Scalar(96);
    Size logical { Scalar(value.width) / scale, Scalar(value.height) / scale };
    return deliver_desktop(
        WindowEvents { rstd::move(value.input),
                       { logical, scale, value.revision + 1, Some(PixelSize { value.width, value.height }), value.corners },
                       redraw,
                       value.close_requested,
                       value.dropped,
                       Some(bool(value.minimized)),
                       Some(bool(value.minimized)),
                       {},
                       reason == detail::WindowWake::Renderer,
                       rstd::move(value.desktop),
                       reason >= detail::WindowWake::Application });
}
auto Window::instance_extensions() -> Result<Vec<vrento::vulkan::Extension>, gpu::Error> {
    if (!configured())
        return Err(gpu::Error { gpu::Stage::State });
    Vec<vrento::vulkan::Extension> result;
    result.push(extension(VK_KHR_SURFACE_EXTENSION_NAME));
    result.push(extension(VK_KHR_WIN32_SURFACE_EXTENSION_NAME));
    return Ok(rstd::move(result));
}
auto Window::create_surface(const vvk::Instance &instance) -> Result<gpu::NativeSurface, gpu::Error> {
    if (!instance || impl_->native.is_none())
        return Err(gpu::Error { gpu::Stage::State });
    auto create = instance.Dispatch().vkCreateWin32SurfaceKHR;
    if (!create)
        return Err(gpu::Error { gpu::Stage::Surface });
    auto &native = **impl_->native;
    VkWin32SurfaceCreateInfoKHR info {};
    info.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    info.hinstance = native.instance();
    info.hwnd = native.handle();
    VkSurfaceKHR surface {};
    auto result = create(*instance, &info, nullptr, &surface);
    if (result != VK_SUCCESS)
        return Err(gpu::Error { gpu::Stage::Surface, result });
    return Ok(gpu::NativeSurface {
        surface,
        Box<dyn<gpu::SurfaceLifetime>>::make(NativeLease<detail::Win32Window>(impl_->native->clone())) });
}
auto Window::pixel_extent() const -> VkExtent2D {
    if (impl_->native.is_none())
        return {};
    auto value = (*impl_->native)->view();
    return { value.width, value.height };
}
auto Window::preferred_composite_alpha() const -> VkCompositeAlphaFlagBitsKHR {
    if (impl_->native.is_some() && (*impl_->native)->alpha_available())
        return VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
}
auto Window::prepare_presentation(VkCompositeAlphaFlagBitsKHR alpha) -> gpu::SurfacePreparation {
    if (impl_->native.is_none())
        return {};
    auto native = impl_->native->clone();
    auto configure = [native = rstd::move(native)](VkCompositeAlphaFlagBitsKHR selected) {
        native->set_presentation_alpha(selected == VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR);
    };
    configure(alpha);
    return { .alpha_changed =
                 Some(Box<dyn<rstd::FnMut<void(VkCompositeAlphaFlagBitsKHR)>>>::make(rstd::move(configure))) };
}
}
