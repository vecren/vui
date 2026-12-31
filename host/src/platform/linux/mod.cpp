module vui.host;
import :window;
import :platform.linux;
import :platform.window_owner;
import vvk;
import :platform.linux.ffi;
import :platform.linux.portal_client;
import :platform.linux.services;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host {
namespace {
struct WakeState {
    int fd;
    struct State : WakeStats {
        detail::WindowWake reason {};
    };
    rstd::sync::Mutex<State> stats;
    explicit WakeState(int value) : fd(value) {}
    ~WakeState() { ffi::close(fd); }
    auto request(detail::WindowWake reason = detail::WindowWake::Redraw) const -> FrameWakeResult {
        auto guard = stats.lock().unwrap();
        auto &state = *guard;
        if (state.closed)
            return FrameWakeResult::Closed;
        if (reason > state.reason)
            state.reason = reason;
        if (state.pending) {
            ++state.coalesced;
            return FrameWakeResult::Coalesced;
        }
        rstd::uint64_t value = 1;
        long written;
        do {
            written = ffi::write(fd, &value, sizeof(value));
        } while (written < 0 && ffi::error_number() == ffi::EINTR);
        if (written != sizeof(value)) {
            ++state.failed;
            return FrameWakeResult::Failed;
        }
        state.pending = true;
        ++state.queued;
        return FrameWakeResult::Queued;
    }
    auto take(detail::WindowWake &reason) const -> bool {
        auto guard = stats.lock().unwrap();
        auto &state = *guard;
        if (!state.pending)
            return false;
        rstd::uint64_t value {};
        long count;
        do {
            count = ffi::read(fd, &value, sizeof(value));
        } while (count < 0 && ffi::error_number() == ffi::EINTR);
        if (count != sizeof(value))
            return false;
        state.pending = false;
        const auto pending = rstd::exchange(state.reason, detail::WindowWake::None);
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
struct PortalRequest {
    Serial id;
    Option<FileChooserOptions> files;
    OpenUriOptions uri;
    Option<detail::OpenPath> path;
    Option<PortalAction> action;

    auto start(detail::LinuxPortal &portal, String parent) -> Result<empty, DesktopPortalError> {
        if (action)
            return portal.submit(id, rstd::move(parent), rstd::move(*action));
        if (files)
            return portal.choose_files(id, rstd::move(parent), rstd::move(*files));
        if (path)
            return portal.open_path(id, rstd::move(parent), rstd::move(*path));
        return portal.open_uri(id, rstd::move(parent), rstd::move(uri));
    }
    auto failed(DesktopPortalError error) const -> DesktopEvent {
        if (action)
            return DesktopEvent::Update(id, PortalUpdate::Finished(Err(error)));
        return files ? DesktopEvent::Files(id, Err(error)) : DesktopEvent::Uri(id, Err(error));
    }
};
} // namespace

struct Window::Impl {
    WindowBackend selected { WindowBackend::Automatic };
    Option<detail::WindowOwner<detail::WaylandWindow>> wayland;
    Option<detail::WindowOwner<detail::X11Window>> x11;
    Option<detail::WindowOwner<detail::EmbeddedWindow>> embedded;
    Option<rstd::sync::Arc<WakeState>> wake;
    Option<Box<detail::LinuxPortal>> portal;
    Option<Box<detail::LinuxServices>> services;
    auto shell() -> detail::LinuxServices & {
        if (!services)
            services = Some(Box<detail::LinuxServices>::make(FrameWaker::make([state = wake->clone()] {
                return state->request(detail::WindowWake::Application);
            })));
        return **services;
    }
    // Wayland exports the parent asynchronously on the window event queue.
    Vec<PortalRequest> pending_portal;
    Vec<DesktopEvent> desktop_events;
    Serial observed_revision {};
    Serial observed_display_revision {};
    WindowTransparency transparency { WindowTransparency::Default };
    Option<WindowTransparency> actual_transparency;
    bool trace_input {};

    auto portal_client() -> detail::LinuxPortal & {
        if (!portal)
            portal = Some(Box<detail::LinuxPortal>::make(FrameWaker::make([state = wake->clone()] {
                return state->request(detail::WindowWake::Application);
            })));
        return **portal;
    }
    auto portal_parent() -> Result<Option<String>, DesktopPortalError> {
        if (wayland)
            return (*wayland)->portal_parent();
        if (x11)
            return Ok(Some(rstd::format("x11:{:x}", (*x11)->window())));
        // The embedder's window is not known; portals accept an empty parent.
        if (embedded)
            return Ok(Some(String::make(""_str)));
        return Err(DesktopPortalError::Unavailable);
    }
    auto pending_request(Serial id) const -> bool {
        if ((wayland && (*wayland)->menu_request_pending(id)) || (x11 && (*x11)->menu_request_pending(id)) ||
            (portal && (*portal)->contains(id)))
            return true;
        for (const auto &waiting : pending_portal)
            if (waiting.id == id)
                return true;
        for (const auto &event : desktop_events)
            if (event.request_id() == id)
                return true;
        return false;
    }
    auto request_portal(PortalRequest request) -> Result<empty, DesktopPortalError> {
        if (!request.id)
            return Err(DesktopPortalError::InvalidArgument);
        if (!wake)
            return Err(DesktopPortalError::Unavailable);
        if (pending_request(request.id))
            return Err(DesktopPortalError::Busy);
        auto parent = portal_parent();
        if (parent.is_err())
            return Err(parent.unwrap_err());
        if (*parent)
            return request.start(portal_client(), rstd::move(**parent));
        if (pending_portal.len() == usize(32))
            return Err(DesktopPortalError::Busy);
        pending_portal.push(rstd::move(request));
        return Ok(empty {});
    }
    void pump_portal() {
        if (!pending_portal.is_empty()) {
            auto parent = portal_parent();
            if (parent.is_err() || *parent) {
                for (auto &request : pending_portal) {
                    if (parent.is_err()) {
                        desktop_events.push(request.failed(parent.as_ref().unwrap_err()));
                        continue;
                    }
                    auto sent = request.start(portal_client(), (**parent).clone());
                    if (sent.is_err())
                        desktop_events.push(request.failed(sent.unwrap_err()));
                }
                pending_portal.clear();
            }
        }
    }
    auto take_desktop_events() -> Vec<DesktopEvent> {
        pump_portal();
        if (portal)
            for (auto &event : (*portal)->take_events())
                desktop_events.push(rstd::move(event));
        if (services)
            (*services)->take_events(desktop_events);
        if (wayland) {
            (*wayland)->take_menu_events(desktop_events);
            (*wayland)->take_file_drops(desktop_events);
        }
        if (x11) {
            (*x11)->take_menu_events(desktop_events);
            (*x11)->take_file_drops(desktop_events);
        }
        return rstd::exchange(desktop_events, Vec<DesktopEvent> {});
    }
};

Window::Window() : impl_(Box<Impl>::make()) {}
Window::~Window() { close(); }

auto Window::open(const char *title, Index width, Index height, WindowBackend backend, WindowDecoration decoration,
                  ClientShadow shadow, Scalar client_corner_radius, WindowTransparency transparency, const char *app_id,
                  WindowIcon icon, bool presentation_feedback)
    -> Result<empty, OpenError> {
    if (impl_->wayland.is_some() || impl_->x11.is_some() || impl_->embedded.is_some() || !title || !width ||
        !height || width > 32768 ||
        height > 32768 || unsigned(backend) > unsigned(WindowBackend::X11) ||
        unsigned(decoration) > unsigned(WindowDecoration::Frameless) ||
        unsigned(transparency) > unsigned(WindowTransparency::Transparent) ||
        unsigned(shadow) > unsigned(ClientShadow::None) || !detail::valid_client_corner_radius(client_corner_radius))
        return Err(OpenError { OpenStage::State, backend });
    if (embed_parent_) {
        if (backend == WindowBackend::Wayland)
            return Err(OpenError { OpenStage::State, backend });
        backend = WindowBackend::X11;
    }
    if (backend == WindowBackend::Automatic) {
        auto session = rstd::env::var("XDG_SESSION_TYPE"_str);
        if (session.is_ok()) {
            if (session->as_str() == "wayland"_str && rstd::env::var_os("WAYLAND_DISPLAY"_str).is_some())
                backend = WindowBackend::Wayland;
            else if (session->as_str() == "x11"_str && rstd::env::var_os("DISPLAY"_str).is_some())
                backend = WindowBackend::X11;
        }
    }
    auto wake_fd = ffi::eventfd(0, ffi::event_flags);
    if (wake_fd < 0)
        return Err(OpenError { OpenStage::Wake, backend });
    auto wake = rstd::sync::Arc<WakeState>::make(wake_fd);
    impl_->transparency = transparency;
    bool wayland_window_failed = false;
    if (backend == WindowBackend::Automatic || backend == WindowBackend::Wayland) {
        auto window = detail::WindowOwner<detail::WaylandWindow>();
        window->input().set_input_tracing(impl_->trace_input);
        auto opened = window->open(title, width, height, nullptr, decoration, shadow, client_corner_radius, app_id, icon, presentation_feedback);
        if (opened.is_ok()) {
            window->input().clipboard().set_waker(
                FrameWaker::make([state = wake.clone()] {
                    return state->request();
                }));
            impl_->wayland = Some(rstd::move(window));
            impl_->selected = WindowBackend::Wayland;
            impl_->wake = Some(rstd::move(wake));
            desktop_closed_ = false;
            impl_->observed_revision = 0;
            impl_->observed_display_revision = 0;
            return Ok(empty {});
        }
        wayland_window_failed = opened.unwrap_err() != detail::WaylandWindowError::Connection;
        if (backend == WindowBackend::Wayland)
            return Err(OpenError { wayland_window_failed ? OpenStage::Window : OpenStage::Display, backend });
    }
    auto window = detail::WindowOwner<detail::X11Window>();
    window->set_input_tracing(impl_->trace_input);
    auto opened = window->open(title, width, height, nullptr, decoration, app_id, shadow, client_corner_radius, transparency, icon, ffi::Window(embed_parent_));
    if (opened.is_err()) {
        if (opened.unwrap_err() != detail::X11WindowError::Connection)
            return Err(OpenError { OpenStage::Window, WindowBackend::X11 });
        if (wayland_window_failed)
            return Err(OpenError { OpenStage::Window, WindowBackend::Wayland });
        return Err(OpenError { OpenStage::Display, backend });
    }
    impl_->x11 = Some(rstd::move(window));
    impl_->selected = WindowBackend::X11;
    impl_->wake = Some(rstd::move(wake));
    desktop_closed_ = false;
    impl_->observed_revision = 0;
    impl_->observed_display_revision = 0;
    return Ok(empty {});
}
auto Window::open_embedded(const char *socket) -> Result<empty, gpu::Error> {
    if (impl_->wayland.is_some() || impl_->x11.is_some() || impl_->embedded.is_some() || !socket)
        return Err(gpu::Error { gpu::Stage::State });
    auto wake_fd = ffi::eventfd(0, ffi::event_flags);
    if (wake_fd < 0)
        return Err(gpu::Error { gpu::Stage::Surface });
    auto wake = rstd::sync::Arc<WakeState>::make(wake_fd);
    auto window = detail::WindowOwner<detail::EmbeddedWindow>();
    if (!window->open(socket))
        return Err(gpu::Error { gpu::Stage::Surface });
    // Frames need a size, so the first Configure completes opening.
    auto started = rstd::time::Instant::now();
    while (!window->configured()) {
        if (window->close_requested() || window->wait_for_events(100, wake->fd, false).is_err() ||
            started.elapsed().as_millis().to_primitive() > 10'000)
            return Err(gpu::Error { gpu::Stage::Surface });
    }
    impl_->embedded = Some(rstd::move(window));
    desktop_closed_ = false;
    impl_->selected = WindowBackend::Embedded;
    impl_->wake = Some(rstd::move(wake));
    impl_->observed_revision = 0;
    impl_->observed_display_revision = 0;
    return Ok(empty {});
}
auto Window::make_embedded_output(vrento::vulkan::DeviceSession session) -> Option<vrento::ExSwapchainOwner> {
    if (impl_->embedded.is_none())
        return None();
    auto link = (*impl_->embedded)->link();
    if (link.is_none())
        return None();
    return Some(detail::make_embed_output(rstd::move(session), rstd::move(*link)));
}
void Window::close() {
    close_desktop();
    impl_->pending_portal.clear();
    impl_->desktop_events.clear();
    impl_->services = None();
    impl_->portal = None();
    if (impl_->wake.is_some())
        (*impl_->wake)->close();
    impl_->wake = None();
    if (impl_->x11.is_some())
        (*impl_->x11)->deactivate();
    if (impl_->wayland.is_some())
        (*impl_->wayland)->deactivate();
    if (impl_->embedded.is_some())
        (*impl_->embedded)->deactivate();
    impl_->wayland = None();
    impl_->x11 = None();
    impl_->embedded = None();
    impl_->selected = WindowBackend::Automatic;
    impl_->actual_transparency = None();
}
auto Window::backend() const -> WindowBackend { return impl_->selected; }
void Window::set_gpu_icon(WindowIcon icon, const gpu::Renderer &renderer) {
    if (impl_->wayland)
        (*impl_->wayland)->set_icon(icon, &renderer);
    else if (impl_->x11)
        (*impl_->x11)->set_icon(icon, &renderer);
}
auto Window::decoration() const -> Option<WindowDecoration> {
    if (impl_->wayland.is_some())
        return (*impl_->wayland)->decoration();
    return impl_->x11.is_some() ? (*impl_->x11)->decoration() : None<WindowDecoration>();
}
auto Window::set_chrome_regions(slice<WindowChromeRegion> regions, Serial generation)
    -> Result<empty, WindowActionError> {
    if (impl_->wayland.is_some())
        return (*impl_->wayland)->set_chrome_regions(regions, generation);
    if (impl_->x11.is_some())
        return (*impl_->x11)->set_chrome_regions(regions, generation);
    return Err(WindowActionError::Unavailable);
}
auto Window::configured() const -> bool {
    if (impl_->wayland.is_some())
        return (*impl_->wayland)->configured();
    if (impl_->embedded.is_some())
        return (*impl_->embedded)->configured();
    return impl_->x11.is_some() && (*impl_->x11)->window() != 0;
}
auto Window::actual_transparency() const -> Option<WindowTransparency> {
    if (impl_->x11)
        return Some((*impl_->x11)->client_transparency());
    if (impl_->actual_transparency && impl_->wayland && (*impl_->wayland)->uses_client_appearance())
        return Some((*impl_->wayland)->client_transparency());
    return impl_->actual_transparency;
}
auto Window::synchronize() -> Result<empty, gpu::Error> {
    if (impl_->wayland.is_some()) {
        auto &native = *impl_->wayland;
        if (native->roundtrip().is_ok())
            return Ok(empty {});
    } else if (impl_->x11.is_some()) {
        auto &native = *impl_->x11;
        if (native->synchronize().is_ok())
            return Ok(empty {});
    } else if (impl_->embedded.is_some()) {
        return Ok(empty {});
    }
    return Err(gpu::Error { gpu::Stage::Surface });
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
auto Window::set_file_drop(bool enabled) -> DesktopResult {
    if (!impl_->wake)
        return Err(DesktopPortalError::Unavailable);
    if (impl_->embedded)
        return Err(DesktopPortalError::Unsupported);
    const bool ready = impl_->wayland ? (*impl_->wayland)->set_file_drop(enabled) : (*impl_->x11)->set_file_drop(enabled);
    if (!ready)
        return Err(DesktopPortalError::Unsupported);
    return Ok(empty {});
}
auto Window::set_system_tray(TrayOptions options) -> DesktopResult {
    auto valid = detail::validate_tray(options);
    if (!valid)
        return valid;
    if (!impl_->wake)
        return Err(DesktopPortalError::Unavailable);
    return impl_->shell().tray(rstd::move(options));
}
auto Window::remove_system_tray() -> DesktopResult {
    if (!impl_->wake)
        return Err(DesktopPortalError::Unavailable);
    if (!impl_->services)
        return Ok(empty {});
    return impl_->shell().remove(DesktopService::Tray, 0);
}
auto Window::show_native_menu(Serial request, Point position, const NativeMenu &menu) -> DesktopResult {
    auto valid = detail::validate_menu(request, position, menu);
    if (!valid)
        return valid;
    if (impl_->pending_request(request))
        return Err(DesktopPortalError::Busy);
    if (impl_->wayland)
        return (*impl_->wayland)->show_native_menu(request, position, menu);
    if (impl_->x11)
        return (*impl_->x11)->show_native_menu(request, position, menu);
    return Err(DesktopPortalError::Unavailable);
}
auto Window::register_global_shortcut(Serial id, GlobalShortcut shortcut) -> DesktopResult {
    auto valid = detail::validate_shortcut(id, shortcut);
    if (!valid)
        return valid;
    auto parent = shortcut_parent();
    if (!parent)
        return Err(parent.unwrap_err());
    return impl_->shell().shortcut(id, rstd::move(shortcut), rstd::move(*parent));
}
auto Window::shortcut_parent() -> DesktopOutcome<String> {
    auto parent = impl_->portal_parent();
    if (!parent)
        return Err(parent.unwrap_err());
    return Ok(*parent ? rstd::move(**parent) : String::make());
}
auto Window::unregister_global_shortcut(Serial id) -> DesktopResult {
    if (!impl_->wake)
        return Err(DesktopPortalError::Unavailable);
    if (!impl_->services || !id)
        return Err(DesktopPortalError::InvalidArgument);
    return impl_->shell().remove(DesktopService::Shortcut, id);
}
auto Window::show_notification(Serial id, DesktopNotification notification) -> DesktopResult {
    auto valid = detail::validate_notification(id, notification);
    if (!valid)
        return valid;
    if (!impl_->wake)
        return Err(DesktopPortalError::Unavailable);
    return impl_->shell().notify(id, rstd::move(notification));
}
auto Window::desktop_capabilities() const -> DesktopCapabilities {
    return { .non_modal_chooser = true, .choose_application = true, .notification_actions = true, .notification_removal = true, .shortcut_configuration = true, .screenshot = true, .interactive_screenshot = true, .print_pdf = true, .print_pdf_file = true, .account = true, .camera = true, .microphone = true, .speakers = true, .location = true, .screen_cast = true, .web_launcher = true, .inhibit_flags = DesktopInhibit::All, .async_tray = true, .async_shortcut = true, .async_notification = true, .async_notification_removal = true, .notifications = true };
}
auto Window::submit_desktop(Serial request, DesktopAction action) -> DesktopResult {
    return impl_->request_portal({ request, {}, {}, {}, Some(rstd::move(action)) });
}
auto Window::remove_notification(Serial id) -> DesktopResult {
    if (!impl_->wake)
        return Err(DesktopPortalError::Unavailable);
    if (!id)
        return Err(DesktopPortalError::InvalidArgument);
    return impl_->shell().remove_notification(id);
}
auto Window::configure_global_shortcut(Serial id) -> DesktopResult {
    if (!impl_->wake)
        return Err(DesktopPortalError::Unavailable);
    if (!id)
        return Err(DesktopPortalError::InvalidArgument);
    auto parent = shortcut_parent();
    if (!parent)
        return Err(parent.unwrap_err());
    return impl_->shell().configure_shortcut(id, rstd::move(*parent));
}
auto Window::watch_desktop_appearance() -> Result<empty, DesktopPortalError> {
    if (!impl_->wake)
        return Err(DesktopPortalError::Unavailable);
    return impl_->portal_client().watch_appearance();
}
auto Window::request_file_chooser(Serial request, FileChooserOptions options)
    -> Result<empty, DesktopPortalError> {
    return impl_->request_portal({ request, Some(rstd::move(options)), {} });
}
auto Window::request_open_uri(Serial request, OpenUriOptions options) -> Result<empty, DesktopPortalError> {
    return impl_->request_portal({ request, {}, rstd::move(options) });
}
auto Window::request_open_file(Serial request, rstd::path::PathBuf path) -> Result<empty, DesktopPortalError> {
    return impl_->request_portal({ request, {}, {}, Some(detail::OpenPath { detail::DesktopPathAction::File, rstd::move(path) }) });
}
auto Window::request_open_folder(Serial request, rstd::path::PathBuf path) -> Result<empty, DesktopPortalError> {
    return impl_->request_portal({ request, {}, {}, Some(detail::OpenPath { detail::DesktopPathAction::Folder, rstd::move(path) }) });
}
auto Window::request_reveal_item(Serial request, rstd::path::PathBuf path) -> Result<empty, DesktopPortalError> {
    return impl_->request_portal({ request, {}, {}, Some(detail::OpenPath { detail::DesktopPathAction::Reveal, rstd::move(path) }) });
}
auto Window::cancel_desktop_request(Serial request) -> bool {
    if ((impl_->wayland && (*impl_->wayland)->cancel_native_menu(request)) ||
        (impl_->x11 && (*impl_->x11)->cancel_native_menu(request))) {
        (void)(*impl_->wake)->request(detail::WindowWake::Application);
        return true;
    }
    for (usize i {}; i < impl_->pending_portal.len(); ++i)
        if (impl_->pending_portal[i].id == request) {
            auto pending = impl_->pending_portal.remove(i);
            impl_->desktop_events.push(pending.failed(DesktopPortalError::Cancelled));
            (void)(*impl_->wake)->request(detail::WindowWake::Application);
            return true;
        }
    return impl_->portal && (*impl_->portal)->cancel(request);
}
auto Window::request_frame_signal() -> Result<Serial, FrameSignalError> {
    if (impl_->wayland.is_some()) {
        auto &window = **impl_->wayland;
        if (window.frame_signal_pending())
            return Err(FrameSignalError::Busy);
        auto result = window.request_frame_signal();
        if (result.is_err())
            return Err(FrameSignalError::Failed);
        return Ok(result.unwrap());
    }
    return Err(impl_->x11.is_some() ? FrameSignalError::Unsupported : FrameSignalError::Unavailable);
}
auto Window::frame_signal(Serial token) const -> Option<bool> {
    return impl_->wayland.is_some() ? (*impl_->wayland)->frame_signal(token) : None<bool>();
}
auto Window::cancel_frame_signal(Serial token) -> bool {
    return impl_->wayland.is_some() && (*impl_->wayland)->cancel_frame_signal(token);
}
void Window::set_input_tracing(bool enabled) {
    impl_->trace_input = enabled;
    if (impl_->wayland.is_some())
        (*impl_->wayland)->input().set_input_tracing(enabled);
    if (impl_->x11.is_some())
        (*impl_->x11)->set_input_tracing(enabled);
}
auto Window::capture(PointerKind kind, bool enabled) -> NativeCaptureResult {
    if (kind != PointerKind::Mouse)
        return NativeCaptureResult::Unsupported;
    if (impl_->x11.is_some())
        return (*impl_->x11)->capture(enabled);
    if (impl_->wayland.is_some())
        return (*impl_->wayland)->input().capture(enabled);
    // The embedder's pointer grab already follows a pressed button.
    if (impl_->embedded.is_some())
        return NativeCaptureResult::Succeeded;
    return NativeCaptureResult::Failed;
}
void Window::set_pointer_cursor(Option<PointerCursorState> state) {
    if (impl_->wayland)
        (*impl_->wayland)->input().set_pointer_cursor(state);
    if (impl_->x11)
        (*impl_->x11)->set_pointer_cursor(state);
    if (impl_->embedded)
        (*impl_->embedded)->set_pointer_cursor(state);
}
auto Window::set_text_input(Option<TextInputState> state) -> NativeTextInputResult {
    if (impl_->wayland.is_some())
        return (*impl_->wayland)->input().set_text_input(rstd::move(state));
    if (impl_->x11.is_some())
        return (*impl_->x11)->set_text_input(rstd::move(state));
    if (impl_->embedded.is_some())
        return (*impl_->embedded)->set_text_input(rstd::move(state));
    return state.is_some() ? NativeTextInputResult::Failed : NativeTextInputResult::Succeeded;
}
auto Window::request_clipboard(Serial id, ClipboardRead read) -> Result<empty, ClipboardError> {
    if (impl_->x11.is_some())
        return (*impl_->x11)->request_clipboard(id, read);
    if (impl_->wayland.is_some())
        return (*impl_->wayland)->input().request_clipboard(id, read);
    return Err(ClipboardError::Unavailable);
}
auto Window::request_clipboard_write(Serial id, Serial activation, ref<str> text) -> Result<empty, ClipboardError> {
    if (impl_->wayland.is_some())
        return (*impl_->wayland)->input().request_clipboard_write(id, activation, text);
    if (impl_->x11.is_some())
        return Err(ClipboardError::Unsupported);
    return Err(ClipboardError::Unavailable);
}
auto Window::write_clipboard(ref<str> text) -> Result<empty, ClipboardError> {
    if (impl_->x11.is_some())
        return (*impl_->x11)->write_clipboard(text);
    if (impl_->wayland.is_some())
        return Err(ClipboardError::Unsupported);
    return Err(ClipboardError::Unavailable);
}
auto Window::resize(Index width, Index height) -> Result<empty, gpu::Error> {
    if (!width || !height || width > 32768 || height > 32768)
        return Err(gpu::Error { gpu::Stage::State });
    if (impl_->wayland.is_some()) {
        if ((*impl_->wayland)->resize(width, height).is_err())
            return Err(gpu::Error { gpu::Stage::State });
        if (impl_->wake.is_some())
            (void)(*impl_->wake)->request();
        return Ok(empty {});
    }
    if (impl_->x11.is_some() && (*impl_->x11)->resize(width, height).is_ok())
        return Ok(empty {});
    return Err(gpu::Error { gpu::Stage::State });
}
auto Window::logical_size() const -> Option<Size> {
    if (impl_->wayland.is_some() && (*impl_->wayland)->surface())
        return Some(Size { Scalar((*impl_->wayland)->width()), Scalar((*impl_->wayland)->height()) });
    if (impl_->x11.is_some() && (*impl_->x11)->window())
        return Some(Size { Scalar((*impl_->x11)->width()), Scalar((*impl_->x11)->height()) });
    if (impl_->embedded.is_some())
        return (*impl_->embedded)->logical_size();
    return None();
}
auto Window::set_minimum_size(Index width, Index height) -> Result<empty, gpu::Error> {
    if (width > 32768 || height > 32768)
        return Err(gpu::Error { gpu::Stage::State });
    if (impl_->wayland.is_some()) {
        if ((*impl_->wayland)->set_minimum_size(width, height).is_err())
            return Err(gpu::Error { gpu::Stage::State });
        if (impl_->wake.is_some())
            (void)(*impl_->wake)->request();
        return Ok(empty {});
    }
    if (impl_->x11.is_some() && (*impl_->x11)->set_minimum_size(width, height).is_ok())
        return Ok(empty {});
    // The embedder lays out the embedded area.
    if (impl_->embedded.is_some())
        return Ok(empty {});
    return Err(gpu::Error { gpu::Stage::State });
}
auto Window::minimum_size() const -> Option<Size> {
    if (impl_->wayland.is_some() && (*impl_->wayland)->surface())
        return Some((*impl_->wayland)->minimum_size());
    if (impl_->x11.is_some() && (*impl_->x11)->window())
        return Some((*impl_->x11)->minimum_size());
    return None();
}
auto Window::position() const -> Option<Point> {
    if (impl_->x11.is_some())
        return (*impl_->x11)->position();
    return None();
}
auto Window::set_position(Point position) -> WindowPositionResult {
    if (!finite(position.x) || !finite(position.y) || position.x < -32768 || position.x > 32767 ||
        position.y < -32768 || position.y > 32767 || int(position.x) != position.x || int(position.y) != position.y)
        return WindowPositionResult::Failed;
    if (impl_->wayland.is_some() && (*impl_->wayland)->surface())
        return WindowPositionResult::Unsupported;
    if (impl_->x11.is_some() && (*impl_->x11)->set_position(int(position.x), int(position.y)).is_ok())
        return WindowPositionResult::Requested;
    return WindowPositionResult::Failed;
}
auto Window::mode() const -> Option<WindowMode> {
    Option<bool> value;
    if (impl_->wayland.is_some())
        value = (*impl_->wayland)->fullscreen();
    else if (impl_->x11.is_some())
        value = (*impl_->x11)->fullscreen();
    if (value.is_none())
        return None();
    return Some(*value ? WindowMode::Fullscreen : WindowMode::Windowed);
}
auto Window::minimized() const -> Option<bool> {
    return impl_->x11.is_some() ? (*impl_->x11)->minimized() : None<bool>();
}
auto Window::capabilities() const -> WindowCapabilities {
    if (impl_->wayland.is_some())
        return (*impl_->wayland)->window_capabilities();
    if (impl_->x11.is_some())
        return { .maximize = (*impl_->x11)->maximize_supported() };
    return {};
}
auto Window::maximized() const -> Option<bool> {
    if (impl_->wayland.is_some())
        return (*impl_->wayland)->maximized();
    return impl_->x11.is_some() ? (*impl_->x11)->maximized() : None<bool>();
}
auto Window::set_maximized(bool enabled) -> Result<empty, WindowActionError> {
    if (impl_->wayland.is_some()) {
        auto result = (*impl_->wayland)->set_maximized(enabled);
        if (result.is_ok() && impl_->wake.is_some())
            (void)(*impl_->wake)->request();
        return result;
    }
    if (impl_->x11.is_some())
        return (*impl_->x11)->set_maximized(enabled);
    return Err(WindowActionError::Unavailable);
}
auto Window::suspended() const -> Option<bool> {
    if (impl_->wayland.is_some())
        return (*impl_->wayland)->suspended();
    return minimized();
}
auto Window::minimize() -> Result<empty, WindowActionError> {
    if (impl_->wayland.is_some()) {
        auto capability = capabilities().minimize;
        if (capability.is_none())
            return Err(WindowActionError::Unavailable);
        if (!*capability)
            return Err(WindowActionError::Unsupported);
        if (!(*impl_->wayland)->minimize())
            return Err(WindowActionError::Failed);
        if (impl_->wake.is_some())
            (void)(*impl_->wake)->request();
        return Ok(empty {});
    }
    if (impl_->x11.is_some())
        return (*impl_->x11)->minimize() ? Result<empty, WindowActionError>(Ok(empty {}))
                                         : Err(WindowActionError::Failed);
    return Err(WindowActionError::Unavailable);
}
auto Window::restore() -> Result<empty, WindowActionError> {
    if (impl_->wayland.is_some())
        return Err(WindowActionError::Unsupported);
    if (impl_->x11.is_some())
        return (*impl_->x11)->restore() ? Result<empty, WindowActionError>(Ok(empty {}))
                                        : Err(WindowActionError::Failed);
    return Err(WindowActionError::Unavailable);
}
auto Window::request_activation(ref<str> token) -> Result<empty, WindowActionError> {
    if (impl_->wayland.is_some())
        return (*impl_->wayland)->request_activation(token);
    if (impl_->x11.is_some())
        return (*impl_->x11)->request_activation(token);
    return Err(WindowActionError::Unavailable);
}
auto Window::displays() const -> DisplaySnapshot {
    if (impl_->wayland.is_some() && (*impl_->wayland)->surface())
        return (*impl_->wayland)->displays();
    if (impl_->x11.is_some() && (*impl_->x11)->window())
        return (*impl_->x11)->displays();
    return {};
}
auto Window::set_mode(WindowMode mode) -> Result<empty, WindowModeError> {
    if (unsigned(mode) > unsigned(WindowMode::Fullscreen))
        return Err(WindowModeError::InvalidValue);
    auto enabled = mode == WindowMode::Fullscreen;
    if (impl_->wayland.is_some()) {
        if ((*impl_->wayland)->set_fullscreen(enabled).is_err())
            return Err(WindowModeError::Unavailable);
        if (impl_->wake.is_some())
            (void)(*impl_->wake)->request();
        return Ok(empty {});
    }
    if (impl_->x11.is_some()) {
        auto supported = (*impl_->x11)->fullscreen_supported();
        if (supported.is_none())
            return Err(WindowModeError::Unavailable);
        if (!*supported)
            return Err(WindowModeError::Unsupported);
        if (!(*impl_->x11)->set_fullscreen(enabled))
            return Err(WindowModeError::Failed);
        return Ok(empty {});
    }
    return Err(WindowModeError::Unavailable);
}
auto Window::wait_any(slice<WindowWait> windows, Index timeout) -> Result<empty, gpu::Error> {
    if (!detail::validate_window_wait(windows))
        return Err(gpu::Error { gpu::Stage::State });
    Vec<ffi::pollfd> fds;
    Vec<detail::WaylandWindow *> prepared;
    struct Cancel {
        Vec<detail::WaylandWindow *> &prepared;
        ~Cancel() {
            for (auto *native : prepared)
                native->cancel_wait_group();
        }
    } guard { prepared };
    for (usize i; i < windows.len(); ++i) {
        const auto &item = windows[i];
        if (!item.window->impl_->wake)
            return Err(gpu::Error { gpu::Stage::State });
        auto &impl = *item.window->impl_;
        fds.push({ (*impl.wake)->fd, ffi::POLLIN, 0 });
        if (!impl.desktop_events.is_empty())
            timeout = 0;
        if (item.session) {
            auto tasks = item.session->local_wait();
            if (tasks.immediate)
                timeout = 0;
            if (tasks.wait_fd)
                fds.push({ tasks.wait_fd->as_raw_fd(), ffi::POLLIN, 0 });
        }
        if (impl.wayland) {
            auto &native = **impl.wayland;
            if (!native.prepare_wait_group(fds, timeout))
                timeout = 0;
            else
                prepared.push(&native);
        } else if (impl.x11) {
            (*impl.x11)->prepare_wait_group(fds, timeout);
        } else if (impl.embedded) {
            if (auto link = (*impl.embedded)->link())
                fds.push({ (*link)->fd(), ffi::POLLIN, 0 });
        }
    }
    if (timeout && ffi::poll(fds.as_mut_slice().as_raw_ptr(), fds.len().to_primitive(), int(rstd::min(timeout, Index(2147483647)))) < 0 && ffi::error_number() != ffi::EINTR)
        return Err(gpu::Error { gpu::Stage::Surface });
    return Ok(empty {});
}
auto Window::wait(Index milliseconds) -> Result<WindowEvents, gpu::Error> {
    return wait(milliseconds, None());
}
auto Window::wait(Index milliseconds, Option<rstd::os::fd::BorrowedFd> runtime) -> Result<WindowEvents, gpu::Error> {
    if (impl_->wake.is_none())
        return Err(gpu::Error { gpu::Stage::State });
    auto &wake = *impl_->wake;
    impl_->pump_portal();
    detail::WindowWake reason {};
    auto timeout = wake->take(reason) || !impl_->desktop_events.is_empty() ? 0 : milliseconds;
    bool redraw = reason == detail::WindowWake::Redraw;
    const int runtime_fd = runtime ? runtime->as_raw_fd() : -1;
    if (impl_->wayland.is_some()) {
        const bool manual_frame = (*impl_->wayland)->frame_signal_pending();
        auto result = (*impl_->wayland)->wait_for_events(timeout, wake->fd, runtime_fd, impl_->observed_display_revision, redraw);
        if (result.is_err())
            return Err(result.unwrap_err());
        if (manual_frame && !(*impl_->wayland)->frame_signal_pending() && reason < detail::WindowWake::Application)
            reason = detail::WindowWake::Application;
    } else if (impl_->x11.is_some()) {
        auto result = (*impl_->x11)->wait_for_events(timeout, wake->fd, runtime_fd, impl_->observed_display_revision, redraw);
        if (result.is_err())
            return Err(result.unwrap_err());
    } else if (impl_->embedded.is_some()) {
        auto result = (*impl_->embedded)->wait_for_events(timeout, wake->fd, redraw, runtime_fd);
        if (result.is_err())
            return Err(result.unwrap_err());
    } else {
        return Err(gpu::Error { gpu::Stage::State });
    }
    (void)wake->take(reason);
    redraw |= reason == detail::WindowWake::Redraw;
    Serial revision {}, dropped {};
    Vec<InputEvent> input;
    bool close_requested {};
    if (impl_->wayland.is_some()) {
        auto &native = *impl_->wayland;
        if (native->failed())
            return Err(gpu::Error { gpu::Stage::Surface });
        revision = native->revision();
        close_requested = native->take_close_request();
        input = native->take_input();
        dropped = native->take_dropped_input();
    } else if (impl_->embedded.is_some()) {
        auto &native = *impl_->embedded;
        revision = native->revision();
        close_requested = native->close_requested();
        input = native->take_input();
        dropped = native->take_dropped_input();
    } else {
        auto &native = *impl_->x11;
        revision = native->revision();
        close_requested = native->take_close_request();
        input = native->take_input();
        dropped = native->take_dropped_input();
    }
    redraw = redraw || revision != impl_->observed_revision;
    impl_->observed_revision = revision;
    auto display_revision = impl_->wayland.is_some() ? (*impl_->wayland)->display_revision()
                            : impl_->x11.is_some()   ? (*impl_->x11)->display_revision()
                                                     : Serial {};
    redraw = redraw || display_revision != impl_->observed_display_revision;
    impl_->observed_display_revision = display_revision;
    const auto surface = impl_->wayland    ? (*impl_->wayland)->surface_info()
                         : impl_->embedded ? (*impl_->embedded)->surface_info()
                                           : (*impl_->x11)->surface_info();
    return deliver_desktop(WindowEvents {
        rstd::move(input),
        surface,
        redraw,
        close_requested,
        dropped,
        minimized(),
        suspended(),
        impl_->wayland.is_some() ? (*impl_->wayland)->frame_opportunity() : None<Serial>(),
        reason == detail::WindowWake::Renderer,
        impl_->take_desktop_events(),
        reason >= detail::WindowWake::Application });
}
auto Window::instance_extensions() -> Result<Vec<vrento::vulkan::Extension>, gpu::Error> {
    if (impl_->selected == WindowBackend::Automatic)
        return Err(gpu::Error { gpu::Stage::State });
    Vec<vrento::vulkan::Extension> result;
    result.push(extension(VK_KHR_SURFACE_EXTENSION_NAME));
    result.push(extension(impl_->selected == WindowBackend::Wayland ? detail::WaylandWindow::surface_extension()
                                                                    : detail::X11Window::surface_extension()));
    return Ok(rstd::move(result));
}
auto Window::create_surface(const vvk::Instance &instance) -> Result<gpu::NativeSurface, gpu::Error> {
    if (impl_->wayland.is_some())
        return detail::WaylandWindow::create_surface(instance, *impl_->wayland);
    if (impl_->x11.is_some())
        return detail::X11Window::create_surface(instance, *impl_->x11);
    return Err(gpu::Error { gpu::Stage::State });
}
auto Window::pixel_extent() const -> VkExtent2D {
    if (impl_->wayland.is_some())
        return (*impl_->wayland)->buffer_extent();
    if (impl_->x11.is_some())
        return (*impl_->x11)->buffer_extent();
    if (impl_->embedded.is_some())
        return (*impl_->embedded)->buffer_extent();
    return {};
}
auto Window::preferred_composite_alpha() const -> VkCompositeAlphaFlagBitsKHR {
    if (impl_->x11 && (*impl_->x11)->wants_alpha())
        return VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    if (impl_->wayland.is_some() && impl_->transparency != WindowTransparency::Opaque &&
        (impl_->transparency == WindowTransparency::Transparent || (*impl_->wayland)->uses_client_appearance()))
        return VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
}
auto Window::prepare_presentation(VkCompositeAlphaFlagBitsKHR alpha) -> gpu::SurfacePreparation {
    const bool transparent = preferred_composite_alpha() == VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR &&
                             alpha == VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    impl_->actual_transparency = Some(transparent ? WindowTransparency::Transparent : WindowTransparency::Opaque);
    if (impl_->x11) {
        auto &native = *impl_->x11;
        native->configure_presentation(transparent);
        gpu::SurfacePreparation preparation;
        if (native->wants_alpha()) {
            auto changed = native.bind_presentation(&detail::X11Window::composite_alpha_changed);
            preparation.alpha_changed = Some(Box<dyn<rstd::FnMut<void(VkCompositeAlphaFlagBitsKHR)>>>::make(
                [changed = rstd::move(changed), wake = make_waker(detail::WindowWake::Application)](VkCompositeAlphaFlagBitsKHR value) mutable {
                    (*changed)(value);
                    if (wake)
                        (void)wake->request();
                }));
        }
        return preparation;
    }
    if (impl_->wayland.is_none())
        return {};
    auto &native = *impl_->wayland;
    if (native->uses_client_appearance())
        native->configure_presentation(transparent);
    gpu::SurfacePreparation preparation {
        .before_present = Some(native.bind_presentation(&detail::WaylandWindow::prepare_frame)),
        .present_rejected = Some(native.bind_presentation(&detail::WaylandWindow::reject_frame)),
        .present_accepted = Some(native.bind_presentation(&detail::WaylandWindow::accept_frame)),
    };
    if (native->observes_presentation()) {
        preparation.observe_present = Some(native.bind_presentation(&detail::WaylandWindow::observe_present));
        preparation.poll_observations = Some(native.bind_presentation(&detail::WaylandWindow::poll_observations));
    }
    if (native->uses_client_appearance() && preferred_composite_alpha() == VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) {
        auto changed = native.bind_presentation(&detail::WaylandWindow::composite_alpha_changed);
        preparation.alpha_changed = Some(Box<dyn<rstd::FnMut<void(VkCompositeAlphaFlagBitsKHR)>>>::make(
            [changed = rstd::move(changed), wake = make_waker(detail::WindowWake::Application)](VkCompositeAlphaFlagBitsKHR value) mutable {
                (*changed)(value);
                if (wake)
                    (void)wake->request();
            }));
    }
    return preparation;
}
} // namespace vui::host
