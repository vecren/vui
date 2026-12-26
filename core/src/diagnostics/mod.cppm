export module vui:diagnostics;
export import :diagnostics.collect;
export import :diagnostics.recompose;
export import :diagnostics.work;
import :types;
using namespace rstd::prelude;

export namespace vui {
struct InputStamp {
    Serial source {}, sequence {};
    rstd::time::Instant received {};
    auto latency_at(rstd::time::Instant observed) const -> Option<Serial> {
        if (!source || !sequence || observed < received)
            return None();
        auto value = observed.duration_since(received).as_nanos().to_primitive();
        return Some(value > ~Serial {} ? ~Serial {} : static_cast<Serial>(value));
    }
};
class InputTraceSource {
    Serial source_ { new_session() }, sequence_ {};

  public:
    InputTraceSource() = default;
    InputTraceSource(const InputTraceSource &) = delete;
    auto operator=(const InputTraceSource &) -> InputTraceSource & = delete;
    auto stamp() -> Option<InputStamp> {
        if (sequence_ == ~Serial {})
            return None();
        return Some(InputStamp { source_, ++sequence_, rstd::time::Instant::now() });
    }
};
struct DiagnosticsOptions {
    bool timings {};
};
using vecdraw::CpuTiming;
using vecdraw::elapsed_nanoseconds;
using vecdraw::CpuTimer;
} // namespace vui
