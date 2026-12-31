export module vui.host:window;
import vvk;
import vui.render;
import :display;
import :desktop;
import :desktop_services;
using namespace rstd::prelude;

export namespace vui::host {
enum class WindowBackend { Automatic,
                           Wayland,
                           X11,
                           Win32,
                           Cocoa,
                           // Drawn offscreen for another process; see Window::open_embedded.
                           Embedded };
enum class OpenStage { State,
                       Wake,
                       Display,
                       Window,
                       Renderer,
                       Session };
struct OpenError : gpu::Error {
    OpenStage origin;
    WindowBackend display;
    OpenError(OpenStage origin, WindowBackend display = WindowBackend::Automatic)
        : gpu::Error(origin == OpenStage::State ? gpu::Stage::State : gpu::Stage::Surface),
          origin(origin), display(display) {}
    OpenError(OpenStage origin, WindowBackend display, gpu::Error cause)
        : gpu::Error(rstd::move(cause)), origin(origin), display(display) {}
    auto message() const -> String;
};
enum class WindowDecoration { System,
                              Client,
                              Frameless };
enum class WindowTransparency { Default,
                                Opaque,
                                Transparent };
// Applies to shadows drawn by the host.
enum class ClientShadow { Default,
                          Subtle,
                          None };
inline constexpr Scalar default_client_corner_radius = 5;
enum class WindowChromeRole { Client,
                              Drag,
                              Maximize };
struct WindowChromeRegion {
    Rect bounds;
    WindowChromeRole role { WindowChromeRole::Client };
};
enum class WindowPositionResult { Requested,
                                  Unsupported,
                                  Failed };
enum class WindowMode { Windowed,
                        Fullscreen };
struct WindowIconBitmap {
    // Physical pixel extent. Scale is independent of the buffer dimensions.
    Index size {}, scale { 1 };
    // Row-major premultiplied native-endian 0xAARRGGBB pixels for a square image.
    slice<rstd::uint32_t> pixels;
};
struct WindowIcon {
    const char *name {};
    slice<WindowIconBitmap> bitmaps;
    // Called synchronously during open with one offscreen renderer shared across icon sizes.
    Option<Bitmap> (*rasterize)(gpu::Renderer &, Index extent) {};
};
enum class WindowModeError { Unavailable,
                             Unsupported,
                             InvalidValue,
                             Failed };
enum class WindowActionError { Unavailable,
                               Unsupported,
                               Failed };
enum class FrameSignalError { Unavailable,
                              Unsupported,
                              Busy,
                              Failed };
struct WindowCapabilities {
    // None means the backend has no capability information for this action.
    Option<bool> minimize, maximize;
    auto operator==(const WindowCapabilities &) const -> bool = default;
};
struct WindowEvents {
    Vec<InputEvent> input;
    SurfaceInfo surface;
    bool redraw {}, close_requested {};
    Serial dropped_input {};
    Option<bool> minimized, suspended;
    Option<Serial> frame_opportunity;
    bool renderer_wake {};
    Vec<DesktopEvent> desktop;
    bool application_wake {};
};

namespace detail {
// Coalescing must never hide an application wake behind a renderer notification.
enum class WindowWake { None,
                        Renderer,
                        Application,
                        Redraw };
}
struct WakeStats {
    Serial queued {}, coalesced {}, failed {};
    bool pending {}, closed {};
};

class Window;
struct WindowWait {
    Window *window {};
    UiSession *session {};
};

class Window final : public gpu::SurfaceHost {
    struct Impl;
    Box<Impl> impl_;
    Serial embed_parent_ {};
    rstd::rc::Rc<detail::DesktopState> desktop_;
    bool desktop_closed_ {};
    friend class DesktopRuntime;
    void close_desktop();
    auto deliver_desktop(WindowEvents events) -> Result<WindowEvents, gpu::Error>;
    friend class Application;
    friend class WindowGroup;
#if defined(_WIN32)
    friend struct WindowDriver;
    auto wait(Index milliseconds, UiSession *session) -> Result<WindowEvents, gpu::Error>;
#endif
#if defined(__linux__) && !defined(__ANDROID__)
    auto shortcut_parent() -> DesktopOutcome<String>;
    void set_gpu_icon(WindowIcon, const gpu::Renderer &);
#endif
    auto submit_desktop(Serial request, DesktopAction action) -> DesktopResult;
    auto make_waker(detail::WindowWake) const -> Option<FrameWaker>;
#if defined(__linux__) && !defined(__ANDROID__)
    // Frames for an embedded window go to this output instead of a Vulkan surface.
    auto make_embedded_output(vrento::vulkan::DeviceSession session) -> Option<vrento::ExSwapchainOwner>;
#endif

  public:
    Window();
    // Wait for any member, then poll each window on the same UI thread.
    static auto wait_any(slice<WindowWait> windows, Index timeout) -> Result<empty, gpu::Error>;
    ~Window();
    Window(const Window &) = delete;
    auto operator=(const Window &) -> Window & = delete;
    // The host-drawn corner radius is in logical pixels, in [0, 128].
    // app_id supplies the desktop entry ID (without ".desktop") on Linux.
    // icon is borrowed only during open and used when the Wayland compositor supports it.
    auto open(const char *title, Index width, Index height, WindowBackend backend = WindowBackend::Automatic,
              WindowDecoration decoration = WindowDecoration::System, ClientShadow shadow = ClientShadow::Default,
              Scalar client_corner_radius = default_client_corner_radius,
              WindowTransparency transparency = WindowTransparency::Default, const char *app_id = nullptr,
              WindowIcon icon = {}, bool presentation_feedback = false)
        -> Result<empty, OpenError>;
#if defined(__linux__) && !defined(__ANDROID__)
    // Connects to an embedder listening on a SOCK_SEQPACKET Unix socket instead of opening a
    // native window. The embedder owns size, scale and input; frames leave as DMA-BUF images.
    auto open_embedded(const char *socket) -> Result<empty, gpu::Error>;
#endif
    void close();
    // Native window to embed into on the next open(); zero opens a top-level window.
    // Only X11 window IDs are supported: open() then selects the X11 backend and fails elsewhere.
    void set_embed_parent(Serial native) { embed_parent_ = native; }
    auto embed_parent() const -> Serial { return embed_parent_; }
    auto backend() const -> WindowBackend;
    auto configured() const -> bool;
    auto actual_transparency() const -> Option<WindowTransparency>;
    auto synchronize() -> Result<empty, gpu::Error>;
    auto wait(Index milliseconds) -> Result<WindowEvents, gpu::Error>;
#if defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
    auto wait(Index milliseconds, Option<rstd::os::fd::BorrowedFd> runtime) -> Result<WindowEvents, gpu::Error>;
#endif
    auto poll() -> Result<WindowEvents, gpu::Error> { return wait(0); }
    auto timing() const -> FrameTiming;
    auto presentation_timing_enabled() const -> bool override;
    auto frame_waker() const -> Option<FrameWaker> { return make_waker(detail::WindowWake::Redraw); }
    // Wakes event processing without requesting another drawing frame.
    auto event_waker() const -> Option<FrameWaker> { return make_waker(detail::WindowWake::Application); }
    auto wake_stats() const -> WakeStats;
    // Wayland signals after the next surface commit; false is pending, true is ready.
    auto request_frame_signal() -> Result<Serial, FrameSignalError>;
    auto frame_signal(Serial token) const -> Option<bool>;
    auto cancel_frame_signal(Serial token) -> bool;
    // Stamps are taken on native queue insertion; toggling does not change queued events.
    void set_input_tracing(bool enabled);
    auto capture(PointerKind kind, bool enabled) -> NativeCaptureResult;
    void set_pointer_cursor(Option<PointerCursorState> state);
    auto set_text_input(Option<TextInputState> state) -> NativeTextInputResult;
    auto request_clipboard(Serial id, ClipboardRead read = ClipboardRead::Text) -> Result<empty, ClipboardError>;
    auto request_clipboard_write(Serial id, Serial activation, ref<str> text) -> Result<empty, ClipboardError>;
    auto write_clipboard(ref<str> text) -> Result<empty, ClipboardError>;
    auto set_file_drop(bool enabled) -> Result<empty, DesktopPortalError>;
    auto set_system_tray(TrayOptions options) -> Result<empty, DesktopPortalError>;
    auto remove_system_tray() -> Result<empty, DesktopPortalError>;
    auto show_native_menu(Serial request, Point position, const NativeMenu &menu) -> Result<empty, DesktopPortalError>;
    auto register_global_shortcut(Serial id, GlobalShortcut shortcut) -> Result<empty, DesktopPortalError>;
    auto unregister_global_shortcut(Serial id) -> Result<empty, DesktopPortalError>;
    auto show_notification(Serial id, DesktopNotification notification) -> Result<empty, DesktopPortalError>;
    auto desktop() -> Desktop;
    auto desktop_capabilities() const -> DesktopCapabilities;
    // Accepted requests emit Update events through Finished. IDs are shared with file and URI requests.
    auto request_desktop(Serial request, DesktopAction action) -> DesktopResult;
    auto remove_notification(Serial id) -> DesktopResult;
#if defined(__linux__) && !defined(__ANDROID__)
    auto request_portal(Serial request, PortalAction action) -> DesktopResult {
        return request_desktop(request, rstd::move(action));
    }
    auto configure_global_shortcut(Serial id) -> DesktopResult;
#endif
    auto watch_desktop_appearance() -> Result<empty, DesktopPortalError>;
    auto request_file_chooser(Serial request, FileChooserOptions options) -> Result<empty, DesktopPortalError>;
    auto request_open_uri(Serial request, OpenUriOptions options) -> Result<empty, DesktopPortalError>;
    // File, folder and reveal requests also complete through DesktopEvent::Uri.
    auto request_open_file(Serial request, rstd::path::PathBuf path) -> Result<empty, DesktopPortalError>;
    auto request_open_folder(Serial request, rstd::path::PathBuf path) -> Result<empty, DesktopPortalError>;
    auto request_reveal_item(Serial request, rstd::path::PathBuf path) -> Result<empty, DesktopPortalError>;
    auto cancel_desktop_request(Serial request) -> bool;
    auto resize(Index width, Index height) -> Result<empty, gpu::Error>;
    auto logical_size() const -> Option<Size>;
    auto set_minimum_size(Index width, Index height) -> Result<empty, gpu::Error>;
    auto minimum_size() const -> Option<Size>;
    auto position() const -> Option<Point>;
    auto set_position(Point position) -> WindowPositionResult;
    // Empty when the backend cannot confirm the decoration.
    auto decoration() const -> Option<WindowDecoration>;
    // Regions use logical window coordinates and the generation from WindowEvents.
    // Resize edges take precedence; later entries override earlier ones. Stale updates are ignored.
    auto set_chrome_regions(slice<WindowChromeRegion> regions, Serial generation) -> Result<empty, WindowActionError>;
    auto mode() const -> Option<WindowMode>;
    auto set_mode(WindowMode mode) -> Result<empty, WindowModeError>;
    auto capabilities() const -> WindowCapabilities;
    auto maximized() const -> Option<bool>;
    auto set_maximized(bool maximized) -> Result<empty, WindowActionError>;
    auto minimized() const -> Option<bool>;
    auto suspended() const -> Option<bool>;
    auto minimize() -> Result<empty, WindowActionError>;
    auto restore() -> Result<empty, WindowActionError>;
    // An empty token is best effort. Success means requested, not necessarily focused.
    auto request_activation(ref<str> token) -> Result<empty, WindowActionError>;
    auto displays() const -> DisplaySnapshot;
    auto instance_extensions() -> Result<Vec<vrento::vulkan::Extension>, gpu::Error> override;
    auto create_surface(const vvk::Instance &instance) -> Result<gpu::NativeSurface, gpu::Error> override;
    auto pixel_extent() const -> VkExtent2D override;
#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
    auto preferred_composite_alpha() const -> VkCompositeAlphaFlagBitsKHR override;
    auto prepare_presentation(VkCompositeAlphaFlagBitsKHR alpha) -> gpu::SurfacePreparation override;
#endif
};
} // namespace vui::host

namespace vui::host::detail {
inline auto validate_window_wait(slice<WindowWait> windows) -> bool {
    if (windows.is_empty())
        return false;
    for (usize i; i < windows.len(); ++i) {
        if (!windows[i].window)
            return false;
        for (usize j; j < i; ++j)
            if (windows[i].window == windows[j].window)
                return false;
    }
    return true;
}

inline auto valid_client_corner_radius(Scalar radius) -> bool { return radius >= 0 && radius <= 128; }

inline auto valid_window_chrome_regions(slice<WindowChromeRegion> regions) -> bool {
    for (const auto &region : regions)
        if (!region.bounds.valid() || unsigned(region.role) > unsigned(WindowChromeRole::Maximize))
            return false;
    return true;
}

inline auto window_chrome_role_at(slice<WindowChromeRegion> regions, Point point) -> WindowChromeRole {
    for (usize end = regions.len(); end != usize(0); --end) {
        const auto &region = regions[end - usize(1)];
        if (region.bounds.contains(point))
            return region.role;
    }
    return WindowChromeRole::Client;
}
} // namespace vui::host::detail
