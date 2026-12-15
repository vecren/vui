module vui.render;
import :vulkan.timestamps;
using namespace rstd::prelude;

namespace vui::gpu::detail {
auto timestamp_duration(Index bits, double period, Serial observation_nanoseconds, Serial begin, Serial end)
    -> Option<double> {
    const f64 tick(period);
    if (!bits || bits > 64 || !tick.is_finite() || period <= 0 ||
        static_cast<double>(observation_nanoseconds) >= tick.ldexp(i32(bits)).to_primitive())
        return None();
    Serial mask = bits == 64 ? ~Serial {} : (Serial { 1 } << bits) - 1;
    return Some(static_cast<double>((end - begin) & mask) * period);
}
} // namespace vui::gpu::detail
