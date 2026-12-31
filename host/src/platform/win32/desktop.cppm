module vui.host:platform.win32.desktop;
import :desktop;
import :platform.win32.ffi;
import :platform.win32.signal;
import :platform.win32.desktop_ffi;
import :platform.win32.location_ffi;
import rstd;
import vui;

namespace vui::host::detail {
using namespace rstd::prelude;

inline auto logical_point(ffi::POINT cursor, rstd::uint32_t dpi) -> Point {
    auto scale = Scalar(96) / Scalar(dpi ? dpi : 96);
    return { Scalar(cursor.x) * scale, Scalar(cursor.y) * scale };
}

class Win32Desktop {
    struct Request {
        Serial id;
        Option<FileChooserOptions> chooser;
        ffi::ShellTarget target {};
        Vec<wchar_t> name;
        Option<NativeMenu> menu;
        Point position;
        Option<DesktopAction> action;
        auto slots() const -> usize { return usize(action ? (action->is_Location() ? 3 : 2) : 1); }
        auto cancelled_event() const -> DesktopEvent {
            if (action)
                return DesktopEvent::Update(id, DesktopUpdate::Finished(Err(DesktopPortalError::Cancelled)));
            if (menu)
                return DesktopEvent::MenuAction(id, 0);
            if (chooser)
                return DesktopEvent::Files(id, Err(DesktopPortalError::Cancelled));
            return DesktopEvent::Uri(id, Err(DesktopPortalError::Cancelled));
        }
    };
    struct Shortcut {
        Serial id;
        int token;
    };
    struct Inhibition {
        Serial id;
        ffi::PowerHold power;
    };
    struct Location {
        Serial id {};
        LocationOptions options;
        bool cancelled {}, started {}, unread {};
    };
    struct Queue {
        Location location;
        Vec<Inhibition> holds;
        Vec<ffi::DesktopPng> screenshots;
        Vec<Request> pending;
        Vec<DesktopEvent> events;
        Option<DesktopAppearance> appearance;
        Serial running {};
        usize running_slots {};
        auto slots() const -> usize {
            auto count = events.len() + holds.len() + running_slots;
            if (location.id)
                count += usize(1 + !location.started + !location.unread);
            for (const auto &request : pending)
                count += request.slots();
            return count;
        }
        bool cancellable {}, cancelled {}, closed {}, watching {};
    };

    ffi::HWND window_ {};
    const Win32Signal *changed_ {};
    bool shell_ready_ {};
    rstd::sync::Mutex<Queue> queue_;
    ffi::ShellDialog dialog_;
    ffi::location::Session location_;
    bool polling_location_ {}, location_pending_ {};
    ffi::ShellIcon tray_icon_, notification_icon_;
    Serial notification_id_ {};
    Option<TrayOptions> tray_;
    Vec<Shortcut> shortcuts_;
    int next_token_ { 1 };
    ffi::UINT taskbar_created_ {};
    bool dropping_ {}, tracking_ {}, tray_open_ {}, confirming_ {};

    auto apply_tray(const TrayOptions &options) -> Result<empty, DesktopPortalError>;
    void emit(DesktopEvent event);
    void drop(ffi::WPARAM handle);
    auto popup(const NativeMenu &menu, ffi::POINT position, bool tray) -> Serial;

    auto post() const -> bool;
    auto enqueue(Request request) const -> Result<empty, DesktopPortalError>;
    void refresh_appearance(bool changed);
    auto choose(const FileChooserOptions &options) -> FileChooserResult;
    auto run(const Request &request) -> DesktopEvent;
    auto run_action(const DesktopAction &action, Option<DesktopUpdate> &update, ffi::PowerHold &power,
                    ffi::DesktopPng &png) -> DesktopResult;
    void dispatch();
    void poll_location();
    void advance_location();

  public:
    void attach(ffi::HWND window, const Win32Signal &changed, bool shell_ready) {
        window_ = window;
        changed_ = &changed;
        shell_ready_ = shell_ready;
        taskbar_created_ = ffi::taskbar_created();
    }
    void close();
    auto message(ffi::UINT value, ffi::WPARAM wparam, ffi::LPARAM lparam) -> bool;
    auto set_file_drop(bool enabled) -> Result<empty, DesktopPortalError>;
    auto set_tray(TrayOptions options) -> Result<empty, DesktopPortalError>;
    auto remove_tray() -> Result<empty, DesktopPortalError>;
    auto register_shortcut(Serial id, const GlobalShortcut &shortcut) -> Result<empty, DesktopPortalError>;
    auto unregister_shortcut(Serial id) -> Result<empty, DesktopPortalError>;
    auto notify(Serial id, const DesktopNotification &notification) -> Result<empty, DesktopPortalError>;
    auto remove_notification(Serial id) -> DesktopResult;
    auto submit(Serial id, DesktopAction action) const -> DesktopResult;
    auto show_menu(Serial id, Point position, const NativeMenu &menu) const -> Result<empty, DesktopPortalError>;
    auto watch_appearance() const -> Result<empty, DesktopPortalError>;
    auto choose_files(Serial id, FileChooserOptions options) const -> Result<empty, DesktopPortalError>;
    auto open_uri(Serial id, OpenUriOptions options) const -> Result<empty, DesktopPortalError>;
    auto open_path(Serial id, DesktopPathAction action, rstd::path::PathBuf path) const
        -> Result<empty, DesktopPortalError>;
    auto cancel(Serial id) const -> bool;
    auto take_events() const -> Vec<DesktopEvent>;
};
} // namespace vui::host::detail
