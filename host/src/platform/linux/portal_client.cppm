module vui.host:platform.linux.portal_client;
import rstd;
import vui;
import :desktop;
using namespace rstd::prelude;

namespace vui::host::detail {
struct PortalClientState;
struct OpenPath {
    DesktopPathAction action;
    rstd::path::PathBuf path;
};

class LinuxPortal {
    rstd::sync::Arc<PortalClientState> state_;

  public:
    explicit LinuxPortal(FrameWaker waker);
    LinuxPortal(const LinuxPortal &) = delete;
    auto operator=(const LinuxPortal &) -> LinuxPortal & = delete;
    ~LinuxPortal();
    auto submit(Serial id, String parent, PortalAction action) -> DesktopResult;
    auto watch_appearance() -> Result<empty, DesktopPortalError>;
    auto choose_files(Serial id, String parent, FileChooserOptions options) -> Result<empty, DesktopPortalError>;
    auto open_uri(Serial id, String parent, OpenUriOptions options) -> Result<empty, DesktopPortalError>;
    auto open_path(Serial id, String parent, OpenPath target) -> Result<empty, DesktopPortalError>;
    auto contains(Serial id) const -> bool;
    auto cancel(Serial id) -> bool;
    auto take_events() -> Vec<DesktopEvent>;
};
} // namespace vui::host::detail
