module vui.host;
import :window;
import :desktop;
import :platform;
import rstd;
using namespace rstd::prelude;

namespace vui::host {
auto Window::request_desktop(Serial request, DesktopAction action) -> DesktopResult {
    constexpr auto invalid = DesktopError::InvalidArgument;
    if (!request)
        return Err(invalid);
    const auto caps = desktop_capabilities();
    bool supported = false;
    if (action.is_Screenshot()) {
        supported = action.as_Screenshot().interactive ? caps.interactive_screenshot : caps.screenshot;
    } else if (action.is_Account()) {
        if (detail::contains_nul(action.as_Account().reason.as_str().as_bytes()))
            return Err(invalid);
        supported = caps.account;
    } else if (action.is_Inhibit()) {
        const auto &item = action.as_Inhibit();
        if (!item.flags || (item.flags & ~DesktopInhibit::All) || detail::contains_nul(item.reason.as_str().as_bytes()))
            return Err(invalid);
        supported = !(item.flags & ~caps.inhibit_flags);
    } else if (action.is_Device()) {
        switch (action.as_Device().device) {
        case DesktopDevice::Camera:
            supported = caps.camera;
            break;
        case DesktopDevice::Microphone:
            supported = caps.microphone;
            break;
        case DesktopDevice::Speakers:
            supported = caps.speakers;
            break;
        default:
            return Err(invalid);
        }
    } else if (action.is_Print()) {
        const auto &item = action.as_Print();
        if (!detail::valid_label(item.title) || !detail::desktop_pdf_header(item.pdf.as_slice()))
            return Err(invalid);
        supported = caps.print_pdf;
    } else if (action.is_PrintFile()) {
        const auto &item = action.as_PrintFile();
        if (!detail::valid_label(item.title) || !detail::validate_local_path(item.path.as_path()))
            return Err(invalid);
        supported = caps.print_pdf_file;
    } else if (action.is_Location()) {
        if (action.as_Location().options.accuracy > 5)
            return Err(invalid);
        supported = caps.location;
#if defined(__linux__) && !defined(__ANDROID__)
    } else if (action.is_ScreenCast()) {
        auto types = action.as_ScreenCast().options.types;
        if (!types || types > 7)
            return Err(invalid);
        supported = caps.screen_cast;
    } else if (action.is_InstallLauncher() || action.is_UninstallLauncher()) {
        supported = caps.web_launcher;
#endif
    }
    if (!supported)
        return Err(DesktopError::Unsupported);
    return submit_desktop(request, rstd::move(action));
}

auto Window::presentation_timing_enabled() const -> bool { return backend() == WindowBackend::Wayland; }

#if !defined(__linux__) || defined(__ANDROID__)
void Window::set_pointer_cursor(Option<PointerCursorState>) {}
#endif

auto Window::timing() const -> FrameTiming {
    auto now = rstd::time::Instant::now().duration_since_epoch().as_nanos().to_primitive();
    return { now > ~Serial {} ? ~Serial {} : Serial(now), {} };
}
} // namespace vui::host
