module vui.host;
import :platform.x11.dispatch;

namespace vui::host::detail {
using namespace rstd::prelude;

auto XiDispatch::open() -> Option<XiDispatch> {
    auto opened = rstd::dlopn::Library::open(rstd::ffi::CStr::from_ptr("libXi.so.6"));
    if (opened.is_err())
        return None();
    auto library = rstd::move(opened).unwrap();
    auto query = library.symbol<decltype(&ffi::XIQueryVersion)>(rstd::ffi::CStr::from_ptr("XIQueryVersion"));
    if (query.is_err())
        return None();
    auto select = library.symbol<decltype(&ffi::XISelectEvents)>(rstd::ffi::CStr::from_ptr("XISelectEvents"));
    auto ungrab = library.symbol<decltype(&ffi::XIUngrabDevice)>(rstd::ffi::CStr::from_ptr("XIUngrabDevice"));
    if (select.is_err() || ungrab.is_err())
        return None();
    auto query_version = rstd::move(query).unwrap();
    auto select_events = rstd::move(select).unwrap();
    auto ungrab_device = rstd::move(ungrab).unwrap();
    if (!query_version || !select_events || !ungrab_device)
        return None();
    return Some(XiDispatch(rstd::move(library), query_version, select_events, ungrab_device));
}
}
