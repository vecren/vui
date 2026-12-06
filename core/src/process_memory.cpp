module;
#include <rstd/macro.hpp>

module vui.process_memory;
import vui;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
auto process_anonymous_rss_bytes() -> Option<Serial> {
#if RSTD_OS_LINUX
    auto file = rstd::fs::File::open(ref<rstd::path::Path>("/proc/self/status"_str));
    if (!file)
        return None();
    rstd::array<u8, 1024> buffer {};
    const auto read = file->read(buffer.as_mut_slice());
    if (!read)
        return None();
    const auto text = rstd::str_::from_utf8(buffer.as_slice().subslice({}, *read));
    if (!text)
        return None();
    const auto fields = (*text).split_once("\nRssAnon:"_str);
    if (!fields)
        return None();
    const auto line = fields->get<1>().split_once("\n"_str);
    if (!line)
        return None();
    const auto anonymous = line->get<0>().trim().strip_suffix(" kB"_str);
    if (!anonymous)
        return None();
    const auto kib = rstd::from_str<u64>(anonymous->trim());
    if (!kib)
        return None();
    return kib->checked_mul(u64(1024)).map([](u64 bytes) { return Serial(bytes.to_primitive()); });
#else
    return None();
#endif
}
}
