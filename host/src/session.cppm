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
auto poll_failed_mutation(UiSession &session) -> Option<MutationResult> {
    for (auto &mutation : session.poll_mutations())
        if (mutation.error)
            return Some(rstd::move(mutation));
    return None();
}
} // namespace vui::host::detail
