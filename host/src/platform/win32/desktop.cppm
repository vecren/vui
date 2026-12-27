module vui.host:platform.win32.desktop;
import :desktop;
import :platform.win32.ffi;
import :platform.win32.signal;
import :platform.win32.desktop_ffi;
import rstd;
import vui;

namespace vui::host::detail {
using namespace rstd::prelude;

class Win32Desktop {
    struct Request {
        Serial id;
        Option<FileChooserOptions> chooser;
        ffi::ShellTarget target {};
        Vec<wchar_t> name;
    };
    struct Queue {
        Vec<Request> pending;
        Vec<DesktopEvent> events;
        Option<DesktopAppearance> appearance;
        Serial running {};
        bool picking {}, cancelled {}, closed {}, watching {};
    };

    ffi::HWND window_ {};
    const Win32Signal *changed_ {};
    bool shell_ready_ {};
    rstd::sync::Mutex<Queue> queue_;
    ffi::ShellDialog dialog_;

    auto post() const -> bool;
    auto enqueue(Request request) const -> Result<empty, DesktopPortalError>;
    void refresh_appearance(bool changed);
    auto choose(const FileChooserOptions &options) -> FileChooserResult;
    auto run(const Request &request) -> DesktopEvent;
    void dispatch();

  public:
    void attach(ffi::HWND window, const Win32Signal &changed, bool shell_ready) {
        window_ = window;
        changed_ = &changed;
        shell_ready_ = shell_ready;
    }
    void close();
    auto message(ffi::UINT value) -> bool;
    auto watch_appearance() const -> Result<empty, DesktopPortalError>;
    auto choose_files(Serial id, FileChooserOptions options) const -> Result<empty, DesktopPortalError>;
    auto open_uri(Serial id, OpenUriOptions options) const -> Result<empty, DesktopPortalError>;
    auto open_path(Serial id, DesktopPathAction action, rstd::path::PathBuf path) const
        -> Result<empty, DesktopPortalError>;
    auto cancel(Serial id) const -> bool;
    auto take_events() const -> Vec<DesktopEvent>;
};
} // namespace vui::host::detail
