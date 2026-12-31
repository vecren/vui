module vui.host:platform.macos.window;
import :platform.input;
import :display;
import :window;
import :desktop;
import rstd;

namespace vui::host::detail {
using namespace rstd::prelude;

struct MacosSnapshot {
    Vec<InputEvent> input;
    Vec<DesktopEvent> desktop;
    bool desktop_ready {};
    Serial revision {}, dropped {};
    Size logical;
    Index pixel_width {}, pixel_height {};
    Scalar scale { 1 };
    bool redraw {}, close_requested {}, minimized {}, suspended {};
};

class MacosWindow {
    struct Impl;
    mutable Box<Impl> impl_;

  public:
    MacosWindow();
    ~MacosWindow();
    MacosWindow(const MacosWindow &) = delete;
    auto operator=(const MacosWindow &) -> MacosWindow & = delete;
    static auto on_main_thread() -> bool;
    static auto post_empty_event() -> bool;
    static void drain_retired();
    auto open(const char *title, Index width, Index height, WindowDecoration decoration) -> bool;
    void deactivate();
    auto alive() const -> bool;
    static auto pump(Index milliseconds, slice<int> runtime_fds = {}) -> bool;
    auto synchronize() -> bool;
    auto snapshot() -> MacosSnapshot;
    auto view() const -> MacosSnapshot;
    void tracing(bool enabled);
    auto metal_layer() const -> const void *;
    auto resize(Index width, Index height) -> bool;
    auto set_minimum_size(Index width, Index height) -> bool;
    auto minimum_size() const -> Size;
    auto position() const -> Option<Point>;
    auto set_position(Point position) -> bool;
    auto fullscreen() const -> bool;
    auto set_fullscreen(bool enabled) -> bool;
    auto set_chrome_regions(slice<WindowChromeRegion> regions, Serial generation) -> Result<empty, WindowActionError>;
    auto maximized() const -> bool;
    auto set_maximized(bool enabled) -> bool;
    auto minimize() -> bool;
    auto restore() -> bool;
    auto displays() const -> DisplaySnapshot;
    auto set_text_input(Option<TextInputState> state) -> NativeTextInputResult;
    auto request_clipboard(Serial id) -> Result<empty, ClipboardError>;
    auto request_clipboard_write(Serial id, Serial activation, ref<str> text) -> Result<empty, ClipboardError>;
    auto write_clipboard(ref<str> text) -> Result<empty, ClipboardError>;
    auto watch_appearance() -> Result<empty, DesktopPortalError>;
    auto choose_files(Serial request, const FileChooserOptions &options) -> Result<empty, DesktopPortalError>;
    auto open_uri(Serial request, const OpenUriOptions &options) -> Result<empty, DesktopPortalError>;
    auto open_path(Serial request, DesktopPathAction action, ref<rstd::path::Path> path)
        -> Result<empty, DesktopPortalError>;
    auto set_file_drop(bool enabled) -> Result<empty, DesktopPortalError>;
    auto set_system_tray(const TrayOptions &options) -> Result<empty, DesktopPortalError>;
    auto remove_system_tray() -> Result<empty, DesktopPortalError>;
    auto show_native_menu(Serial request, Point position, const NativeMenu &menu) -> Result<empty, DesktopPortalError>;
    auto register_global_shortcut(Serial id, const GlobalShortcut &shortcut) -> Result<empty, DesktopPortalError>;
    auto unregister_global_shortcut(Serial id) -> Result<empty, DesktopPortalError>;
    auto show_notification(Serial id, const DesktopNotification &notification) -> Result<empty, DesktopPortalError>;
    auto desktop_capabilities() const -> DesktopCapabilities;
    auto submit_desktop(Serial request, const DesktopAction &action) -> DesktopResult;
    auto remove_notification(Serial id) -> DesktopResult;
    auto cancel_desktop_request(Serial request) -> bool;
};
} // namespace vui::host::detail
