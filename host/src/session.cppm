export module vui.host:session;
import vui;

using namespace rstd::prelude;

export namespace vui::host {
auto install_system_text(UiDocument &document) -> Result<empty, UiError> {
    auto service = Box<vectext::SystemTextService>::make();
    if (!service->collection())
        return Err(UiError::TextServiceMissing);
    return document.set_text_service(
        Box<TextService>::from_raw(rstd::move(service).into_raw().template cast<TextService>()));
}
} // namespace vui::host

namespace vui::host::detail {
template <class Host>
struct HostClipboard {
    Host &host;

    auto get_clip_entry(Serial id, ClipboardRead read) -> ClipboardResult<ClipEntry> {
        auto result = host.request_clipboard(id, read);
        if (!result)
            return Err(result.unwrap_err());
        return Ok(rstd::task::Poll<ClipEntry>::Pending());
    }

    auto set_text(Serial id, Serial activation, ref<str> text) -> ClipboardResult<void> {
        auto result = host.request_clipboard_write(id, activation, text);
        if (result)
            return Ok(rstd::task::Poll<void>::Pending());
        if (result.unwrap_err() != ClipboardError::Unsupported)
            return Err(result.unwrap_err());
        auto written = host.write_clipboard(text);
        if (!written)
            return Err(written.unwrap_err());
        return Ok(rstd::task::Poll<void>::Ready());
    }
};

auto poll_failed_mutation(UiSession &session) -> Option<MutationResult> {
    for (auto &mutation : session.poll_mutations())
        if (mutation.error)
            return Some(rstd::move(mutation));
    return None();
}
} // namespace vui::host::detail
