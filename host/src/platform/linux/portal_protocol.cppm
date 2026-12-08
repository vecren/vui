module vui.host:platform.linux.portal_protocol;
import :desktop;
import dbusto;
using namespace rstd::prelude;

namespace vui::host::detail::portal {
auto bus_error(const dbusto::Error &) -> DesktopPortalError;
auto appearance_call() -> dbusto::Message;
auto appearance_reply(const dbusto::Message &) -> Result<DesktopColorScheme, DesktopPortalError>;
auto appearance_changed(const dbusto::Message &) -> Option<DesktopColorScheme>;
auto appearance_match() -> ref<str>;
auto response_match() -> ref<str>;
auto owner_loss_match() -> ref<str>;
auto desktop_owner_lost(const dbusto::Message &) -> bool;
auto version_call(ref<str> interface) -> dbusto::Message;
auto version_reply(const dbusto::Message &) -> Result<u32, DesktopPortalError>;
auto request_path(ref<str> unique_name, ref<str> token) -> String;
auto request_close(ref<str> path) -> dbusto::Message;
auto file_chooser_call(ref<str> parent, ref<str> token, const FileChooserOptions &)
    -> Result<dbusto::Message, DesktopPortalError>;
auto open_uri_call(ref<str> parent, ref<str> token, const OpenUriOptions &)
    -> Result<dbusto::Message, DesktopPortalError>;
auto request_handle(const dbusto::Message &) -> Result<String, DesktopPortalError>;
auto is_response(const dbusto::Message &) -> bool;
auto file_chooser_result(const dbusto::Message &) -> Result<Vec<String>, DesktopPortalError>;
auto open_uri_result(const dbusto::Message &) -> Result<empty, DesktopPortalError>;
} // namespace vui::host::detail::portal
