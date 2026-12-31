module vui.host:platform.linux.portal_protocol;
import :desktop;
import dbusto;
using namespace rstd::prelude;

namespace vui::host::detail::portal {
auto bus_error(const dbusto::Error &) -> DesktopPortalError;
auto appearance_call() -> dbusto::Message;
auto appearance_reply(const dbusto::Message &) -> DesktopAppearanceResult;
auto appearance_changed(const dbusto::Message &, DesktopAppearance current) -> Option<DesktopAppearance>;
auto appearance_match() -> ref<str>;
auto response_match() -> ref<str>;
enum class OwnerChange { Acquired,
                         Lost,
                         Replaced };
auto owner_change_match() -> ref<str>;
auto desktop_owner_change(const dbusto::Message &) -> Option<OwnerChange>;
auto version_call(ref<str> interface) -> dbusto::Message;
auto version_reply(const dbusto::Message &) -> Result<u32, DesktopPortalError>;
auto request_path(ref<str> unique_name, ref<str> token) -> String;
auto request_close(ref<str> path) -> dbusto::Message;
auto file_chooser_call(ref<str> parent, ref<str> token, const FileChooserOptions &)
    -> Result<dbusto::Message, DesktopPortalError>;
auto open_uri_call(ref<str> parent, ref<str> token, const OpenUriOptions &)
    -> Result<dbusto::Message, DesktopPortalError>;
auto open_path_call(String parent, ref<str> token, DesktopPathAction, rstd::os::fd::OwnedFd) -> dbusto::Message;
auto file_manager_call(ref<rstd::path::Path> path, DesktopPathAction action) -> dbusto::Message;
auto request_handle(const dbusto::Message &) -> Result<String, DesktopPortalError>;
auto is_response(const dbusto::Message &) -> bool;
auto response(const dbusto::Message &) -> Result<dbusto::PropertyMap, DesktopPortalError>;
auto file_chooser_result(const dbusto::Message &) -> Result<Vec<String>, DesktopPortalError>;
auto open_uri_result(const dbusto::Message &) -> Result<empty, DesktopPortalError>;
} // namespace vui::host::detail::portal
