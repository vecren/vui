module vui;
import :modifier.draw_cache;
import :state.observation;
using namespace rstd::prelude;

namespace vui::detail {
auto draw_cache_reads_current(slice<state::ObservedRead> reads) -> bool {
    for (const auto &read : reads)
        if (!read.graph.matches_version(read.value, read.version))
            return false;
    return true;
}

auto replay_draw_cache_reads(slice<state::ObservedRead> reads) -> Result<empty, UiError> {
    // Keep the document's paint subscriptions up to date even on a cache hit.
    if (auto observer = state::ReadTracking::current())
        for (const auto &read : reads)
            if (observer->observed(read.graph, read.value, read.version).is_some())
                return Err(UiError::InvalidValue);
    return Ok(empty {});
}
}
