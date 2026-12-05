module vui;
import :modifier.draw_cache;
using namespace rstd::prelude;

namespace vui::detail {
auto DrawCacheReadCapture::observed(const state::GraphView &graph, const state::NodeId &value, state::Version version)
    -> Option<state::StateError> {
    if (error_.is_some())
        return error_;
    for (const auto &read : reads)
        if (read.value == value)
            return None();
    if (parent_)
        error_ = parent_->observed(graph, value, version);
    if (error_.is_none())
        reads.push({ graph, value, version });
    return error_;
}

auto draw_cache_reads_current(slice<DrawCacheRead> reads) -> bool {
    for (const auto &read : reads)
        if (!read.graph.matches_version(read.value, read.version))
            return false;
    return true;
}

auto replay_draw_cache_reads(slice<DrawCacheRead> reads) -> Result<empty, UiError> {
    // Keep the document's paint subscriptions up to date even on a cache hit.
    if (auto observer = state::ReadTracking::current())
        for (const auto &read : reads)
            if (observer->observed(read.graph, read.value, read.version).is_some())
                return Err(UiError::InvalidValue);
    return Ok(empty {});
}
}
