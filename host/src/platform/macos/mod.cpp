module;
#include <rstd/macro.hpp>

module vui.host;
#if RSTD_OS_MACOS
import vvk;
import :platform.macos;
import :desktop;
import :platform.window_owner;
using namespace rstd::prelude;

namespace vui::host {
namespace {
struct WakeState {
    struct State : WakeStats {
        detail::WindowWake reason {};
    };
    rstd::sync::Mutex<State> stats;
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
        if (!detail::MacosWindow::post_empty_event()) {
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
auto extension(const char *name) -> vrento::vulkan::Extension {
    return { true, rstd::ffi::CStr::from_ptr(name).to_str().unwrap() };
}
} // namespace

struct Window::Impl {
    Option<detail::WindowOwner<detail::MacosWindow>> native;
    Option<rstd::sync::Arc<WakeState>> wake;
    Serial observed_revision {};
    WindowDecoration decoration { WindowDecoration::System };
    bool trace_input {};
};

Window::Window() : impl_(Box<Impl>::make()) {}
Window::~Window() { close(); }

auto Window::open(const char *title, Index width, Index height, WindowBackend backend, WindowDecoration decoration,
                  ClientShadow shadow, Scalar client_corner_radius, WindowTransparency transparency, const char *,
                  WindowIcon, bool)
    -> Result<empty, OpenError> {
    if (embed_parent_ || !detail::MacosWindow::on_main_thread() || impl_->native.is_some() || !title || !width || !height ||
        width > 32768 || height > 32768 || (backend != WindowBackend::Automatic && backend != WindowBackend::Cocoa) ||
        unsigned(decoration) > unsigned(WindowDecoration::Frameless) ||
        unsigned(transparency) > unsigned(WindowTransparency::Transparent) ||
        unsigned(shadow) > unsigned(ClientShadow::None) || !detail::valid_client_corner_radius(client_corner_radius))
        return Err(OpenError { OpenStage::State, backend });
    detail::MacosWindow::drain_retired();
    auto native = detail::WindowOwner<detail::MacosWindow>();
    native->tracing(impl_->trace_input);
    if (!native->open(title, width, height, decoration))
        return Err(OpenError { OpenStage::Window, WindowBackend::Cocoa });
    impl_->native = Some(rstd::move(native));
    impl_->wake = Some(rstd::sync::Arc<WakeState>::make());
    desktop_closed_ = false;
    impl_->observed_revision = 0;
    impl_->decoration = decoration;
    return Ok(empty {});
}
void Window::close() {
    close_desktop();
    if (impl_->wake.is_some())
        (*impl_->wake)->close();
    if (impl_->native.is_some())
        (*impl_->native)->deactivate();
    impl_->wake = None();
    impl_->native = None();
    if (detail::MacosWindow::on_main_thread())
        detail::MacosWindow::drain_retired();
}
auto Window::backend() const -> WindowBackend {
    return impl_->native.is_some() ? WindowBackend::Cocoa : WindowBackend::Automatic;
}
auto Window::configured() const -> bool { return impl_->native.is_some() && (*impl_->native)->alive(); }
auto Window::actual_transparency() const -> Option<WindowTransparency> {
    return configured() ? Some(WindowTransparency::Opaque) : None<WindowTransparency>();
}
auto Window::synchronize() -> Result<empty, gpu::Error> {
    if (!detail::MacosWindow::on_main_thread())
        return Err(gpu::Error { gpu::Stage::State });
    detail::MacosWindow::drain_retired();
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
auto Window::capture(PointerKind, bool) -> NativeCaptureResult {
    return configured() ? NativeCaptureResult::Unsupported : NativeCaptureResult::Failed;
}
auto Window::set_text_input(Option<TextInputState> state) -> NativeTextInputResult {
    if (state.is_some() && !state->valid())
        return NativeTextInputResult::Failed;
    if (impl_->native.is_none())
        return state.is_none() ? NativeTextInputResult::Succeeded : NativeTextInputResult::Failed;
    return (*impl_->native)->set_text_input(rstd::move(state));
}
auto Window::request_clipboard(Serial id, ClipboardRead) -> Result<empty, ClipboardError> {
    if (!configured())
        return Err(ClipboardError::Unavailable);
    return (*impl_->native)->request_clipboard(id);
}
auto Window::request_clipboard_write(Serial id, Serial activation, ref<str> text) -> Result<empty, ClipboardError> {
    if (!configured())
        return Err(ClipboardError::Unavailable);
    return (*impl_->native)->request_clipboard_write(id, activation, text);
}
auto Window::write_clipboard(ref<str> text) -> Result<empty, ClipboardError> {
    if (!configured())
        return Err(ClipboardError::Unavailable);
    return (*impl_->native)->write_clipboard(text);
}
auto Window::watch_desktop_appearance() -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->watch_appearance();
}
auto Window::request_file_chooser(Serial request, FileChooserOptions options) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->choose_files(request, options);
}
auto Window::request_open_uri(Serial request, OpenUriOptions options) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->open_uri(request, options);
}
auto Window::request_open_file(Serial request, rstd::path::PathBuf path) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->open_path(request, detail::DesktopPathAction::File, path.as_path());
}
auto Window::request_open_folder(Serial request, rstd::path::PathBuf path) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->open_path(request, detail::DesktopPathAction::Folder, path.as_path());
}
auto Window::request_reveal_item(Serial request, rstd::path::PathBuf path) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->open_path(request, detail::DesktopPathAction::Reveal, path.as_path());
}
auto Window::set_file_drop(bool enabled) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->set_file_drop(enabled);
}
auto Window::set_system_tray(TrayOptions options) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->set_system_tray(options);
}
auto Window::remove_system_tray() -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->remove_system_tray();
}
auto Window::show_native_menu(Serial request, Point position, const NativeMenu &menu) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->show_native_menu(request, position, menu);
}
auto Window::register_global_shortcut(Serial id, GlobalShortcut shortcut) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->register_global_shortcut(id, shortcut);
}
auto Window::unregister_global_shortcut(Serial id) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->unregister_global_shortcut(id);
}
auto Window::show_notification(Serial id, DesktopNotification notification) -> Result<empty, DesktopPortalError> {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->show_notification(id, notification);
}
auto Window::desktop_capabilities() const -> DesktopCapabilities {
    return configured() ? (*impl_->native)->desktop_capabilities() : DesktopCapabilities {};
}
auto Window::submit_desktop(Serial request, DesktopAction action) -> DesktopResult {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->submit_desktop(request, action);
}
auto Window::remove_notification(Serial id) -> DesktopResult {
    if (!configured())
        return Err(DesktopPortalError::Unavailable);
    return (*impl_->native)->remove_notification(id);
}
auto Window::cancel_desktop_request(Serial request) -> bool {
    return configured() && (*impl_->native)->cancel_desktop_request(request);
}
auto Window::resize(Index width, Index height) -> Result<empty, gpu::Error> {
    if (!impl_->native.is_some() || !width || !height || width > 32768 || height > 32768 ||
        !(*impl_->native)->resize(width, height))
        return Err(gpu::Error { gpu::Stage::State });
    return Ok(empty {});
}
auto Window::logical_size() const -> Option<Size> {
    return impl_->native.is_some() ? Some((*impl_->native)->view().logical) : None<Size>();
}
auto Window::set_minimum_size(Index width, Index height) -> Result<empty, gpu::Error> {
    if (impl_->native.is_none() || width > 32768 || height > 32768 ||
        !(*impl_->native)->set_minimum_size(width, height))
        return Err(gpu::Error { gpu::Stage::State });
    return Ok(empty {});
}
auto Window::minimum_size() const -> Option<Size> {
    return impl_->native.is_some() ? Some((*impl_->native)->minimum_size()) : None<Size>();
}
auto Window::position() const -> Option<Point> {
    return impl_->native.is_some() ? (*impl_->native)->position() : None<Point>();
}
auto Window::set_position(Point value) -> WindowPositionResult {
    if (impl_->native.is_none() || !finite(value.x) || !finite(value.y))
        return WindowPositionResult::Failed;
    return (*impl_->native)->set_position(value) ? WindowPositionResult::Requested : WindowPositionResult::Failed;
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
auto Window::decoration() const -> Option<WindowDecoration> {
    return configured() ? Some(WindowDecoration(impl_->decoration)) : None<WindowDecoration>();
}
auto Window::set_chrome_regions(slice<WindowChromeRegion> regions, Serial generation)
    -> Result<empty, WindowActionError> {
    if (!configured())
        return Err(WindowActionError::Unavailable);
    if (impl_->decoration == WindowDecoration::System)
        return Err(WindowActionError::Unsupported);
    return (*impl_->native)->set_chrome_regions(regions, generation);
}
auto Window::capabilities() const -> WindowCapabilities { return {}; }
auto Window::maximized() const -> Option<bool> {
    return configured() ? Some((*impl_->native)->maximized()) : None<bool>();
}
auto Window::set_maximized(bool enabled) -> Result<empty, WindowActionError> {
    if (!configured())
        return Err(WindowActionError::Unavailable);
    return (*impl_->native)->set_maximized(enabled) ? Result<empty, WindowActionError>(Ok(empty {}))
                                                    : Err(WindowActionError::Failed);
}
auto Window::minimized() const -> Option<bool> {
    return impl_->native.is_some() ? Some(bool((*impl_->native)->view().minimized)) : None<bool>();
}
auto Window::suspended() const -> Option<bool> {
    return impl_->native.is_some() ? Some(bool((*impl_->native)->view().suspended)) : None<bool>();
}
auto Window::minimize() -> Result<empty, WindowActionError> {
    if (!configured())
        return Err(WindowActionError::Unavailable);
    return (*impl_->native)->minimize() ? Result<empty, WindowActionError>(Ok(empty {}))
                                        : Err(WindowActionError::Failed);
}
auto Window::restore() -> Result<empty, WindowActionError> {
    if (!configured())
        return Err(WindowActionError::Unavailable);
    return (*impl_->native)->restore() ? Result<empty, WindowActionError>(Ok(empty {})) : Err(WindowActionError::Failed);
}
auto Window::request_activation(ref<str>) -> Result<empty, WindowActionError> {
    return Err(configured() ? WindowActionError::Unsupported : WindowActionError::Unavailable);
}
auto Window::displays() const -> DisplaySnapshot {
    return configured() ? (*impl_->native)->displays() : DisplaySnapshot {};
}
auto Window::wait_any(slice<WindowWait> windows, Index timeout) -> Result<empty, gpu::Error> {
    if (!detail::MacosWindow::on_main_thread() || !detail::validate_window_wait(windows))
        return Err(gpu::Error { gpu::Stage::State });
    detail::MacosWindow::drain_retired();
    Vec<int> descriptors;
    for (const auto &entry : windows) {
        if (!entry.window->configured())
            return Err(gpu::Error { gpu::Stage::State });
        const auto &impl = *entry.window->impl_;
        const auto state = (*impl.native)->view();
        if ((*impl.wake)->snapshot().pending || state.redraw || state.desktop_ready || state.revision != impl.observed_revision)
            timeout = 0;
        if (entry.session && timeout) {
            auto runtime = entry.session->local_wait();
            if (runtime.immediate)
                timeout = 0;
            else if (runtime.wait_fd) {
                const auto fd = runtime.wait_fd->as_raw_fd();
                bool watched {};
                for (auto current : descriptors)
                    watched |= current == fd;
                if (!watched)
                    descriptors.push(int(fd));
            }
        }
    }
    if (!detail::MacosWindow::pump(timeout, descriptors.as_slice()))
        return Err(gpu::Error { gpu::Stage::Surface });
    return Ok(empty {});
}
auto Window::wait(Index milliseconds) -> Result<WindowEvents, gpu::Error> {
    return wait(milliseconds, None());
}
auto Window::wait(Index milliseconds, Option<rstd::os::fd::BorrowedFd> runtime) -> Result<WindowEvents, gpu::Error> {
    if (!detail::MacosWindow::on_main_thread() || !configured() || impl_->wake.is_none())
        return Err(gpu::Error { gpu::Stage::State });
    auto &native = **impl_->native;
    auto &wake = **impl_->wake;
    detail::MacosWindow::drain_retired();
    detail::WindowWake reason {};
    bool woke = wake.take(reason);
    auto before = native.view();
    auto timeout = woke || before.redraw || before.desktop_ready || before.revision != impl_->observed_revision
                       ? Index(0)
                       : milliseconds;
    int fd = runtime ? runtime->as_raw_fd() : -1;
    if (!detail::MacosWindow::pump(timeout, slice<int>::from_raw_parts(&fd, usize(fd >= 0))))
        return Err(gpu::Error { gpu::Stage::Surface });
    (void)wake.take(reason);
    auto state = native.snapshot();
    bool redraw = reason == detail::WindowWake::Redraw || state.redraw || state.revision != impl_->observed_revision;
    impl_->observed_revision = state.revision;
    return deliver_desktop(WindowEvents {
        rstd::move(state.input),
        { state.logical, state.scale, state.revision + 1, Some(PixelSize { state.pixel_width, state.pixel_height }) },
        redraw,
        state.close_requested,
        state.dropped,
        Some(bool(state.minimized)),
        Some(bool(state.suspended)),
        {},
        reason == detail::WindowWake::Renderer,
        rstd::move(state.desktop),
        reason >= detail::WindowWake::Application });
}
auto Window::instance_extensions() -> Result<Vec<vrento::vulkan::Extension>, gpu::Error> {
    if (!configured())
        return Err(gpu::Error { gpu::Stage::State });
    Vec<vrento::vulkan::Extension> result;
    result.push(extension(VK_KHR_SURFACE_EXTENSION_NAME));
    result.push(extension(VK_EXT_METAL_SURFACE_EXTENSION_NAME));
    return Ok(rstd::move(result));
}
auto Window::create_surface(const vvk::Instance &instance) -> Result<gpu::NativeSurface, gpu::Error> {
    if (!configured() || !instance)
        return Err(gpu::Error { gpu::Stage::State });
    auto create = instance.Dispatch().vkCreateMetalSurfaceEXT;
    auto layer = (*impl_->native)->metal_layer();
    if (!create || !layer)
        return Err(gpu::Error { gpu::Stage::Surface });
    VkMetalSurfaceCreateInfoEXT info {};
    info.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
    info.pLayer = layer;
    VkSurfaceKHR surface {};
    auto result = create(*instance, &info, nullptr, &surface);
    if (result != VK_SUCCESS)
        return Err(gpu::Error { gpu::Stage::Surface, result });
    return Ok(gpu::NativeSurface { surface, impl_->native->lease() });
}
auto Window::pixel_extent() const -> VkExtent2D {
    if (impl_->native.is_none())
        return {};
    auto state = (*impl_->native)->view();
    return { state.pixel_width, state.pixel_height };
}
} // namespace vui::host
#endif
