module vui.render:common.batch;
import :common.stats;
import vui;
import rstd;

using namespace rstd::prelude;

namespace vui::gpu::detail {
enum class BatchBreak { None,
                        Start,
                        Disabled,
                        Pipeline,
                        Texture,
                        Sampler };

inline void record_batch(DrawStats &stats, BatchBreak reason, Index count) {
    switch (reason) {
    case BatchBreak::None:
        stats.merged_items += count;
        return;
    case BatchBreak::Start:
        ++stats.pass_starts;
        break;
    case BatchBreak::Disabled:
        ++stats.disabled_breaks;
        break;
    case BatchBreak::Pipeline:
        ++stats.pipeline_breaks;
        break;
    case BatchBreak::Texture:
        ++stats.texture_breaks;
        break;
    case BatchBreak::Sampler:
        ++stats.sampler_breaks;
        break;
    }
    ++stats.batches;
    stats.merged_items += count - 1;
}

struct BatchMatch {
    bool pipeline { true }, textures { true }, samplers { true };

    constexpr auto reason() const -> BatchBreak {
        if (!pipeline)
            return BatchBreak::Pipeline;
        if (!textures)
            return BatchBreak::Texture;
        return samplers ? BatchBreak::None : BatchBreak::Sampler;
    }
};

// A replayed run can span several instances. Never merge across a gap in the instance stream.
auto extend_batch(auto *previous, auto first, auto count, bool enabled, auto compare) -> BatchBreak {
    if (!previous)
        return BatchBreak::Start;
    if (!enabled)
        return BatchBreak::Disabled;
    const auto reason = compare(*previous).reason();
    if (reason != BatchBreak::None)
        return reason;
    if (first < previous->first || first - previous->first != previous->count)
        return BatchBreak::Start;
    previous->count += count;
    return BatchBreak::None;
}

void for_each_batch(usize length, auto select, auto compare, auto emit) {
    for (usize first {}; first < length;) {
        const auto &head = select(first);
        auto end = first + usize(1);
        while (end < length && compare(head, select(end)).reason() == BatchBreak::None)
            ++end;
        emit(first, end - first);
        first = end;
    }
}
} // namespace vui::gpu::detail
