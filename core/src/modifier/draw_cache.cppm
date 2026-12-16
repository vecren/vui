export module vui:modifier.draw_cache;
import :modifier.protocol;
import :paint.protocol;
import :state.graph;
import :state.tracking;
import :state.observation;
using namespace rstd::prelude;

namespace vui::detail {
auto draw_cache_reads_current(slice<state::ObservedRead> reads) -> bool;
auto replay_draw_cache_reads(slice<state::ObservedRead> reads) -> Result<empty, UiError>;
}

export namespace vui {
template <class T>
class DrawCache {
    Option<T> value_;
    Size size_;
    Vec<state::ObservedRead> reads_;

  public:
    // Invalidate the draw as well when changing the builder's configuration.
    void invalidate() {
        value_ = None();
        reads_.clear();
    }

    // The returned value is owned by this cache until the next rebuild or invalidation.
    template <class Build>
    auto get(ModifierDrawContext &context, Build &&build) -> Result<const T *, UiError> {
        const auto size = context.paint().size();
        if (value_.is_some() && size_ == size && detail::draw_cache_reads_current(reads_.as_slice())) {
            auto replayed = detail::replay_draw_cache_reads(reads_.as_slice());
            if (replayed.is_err())
                return Err(replayed.unwrap_err());
            return Ok(rstd::addressof(*value_));
        }
        invalidate();
        state::ReadCapture capture(state::ReadTracking::current());
        auto built = [&]() -> Result<T, UiError> {
            state::ReadTracking tracking(capture);
            return rstd::forward<Build>(build)(size);
        }();
        if (built.is_err())
            return Err(built.unwrap_err());
        if (capture.error.is_some() || !detail::draw_cache_reads_current(capture.reads.as_slice()))
            return Err(UiError::InvalidValue);
        value_ = Some(built.unwrap());
        size_ = size;
        reads_ = rstd::move(capture.reads);
        return Ok(rstd::addressof(*value_));
    }
};
}
