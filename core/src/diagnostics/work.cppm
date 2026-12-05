export module vui:diagnostics.work;
import :types;
import rstd.bench;
using namespace rstd::prelude;
namespace probe = rstd::bench::probe;

export namespace vui {
enum class UiWork {
    Advance,
    Settle,
    SettleInput,
    Synchronize,
    PointerAvailability,
    InputAvailability,
    FocusAvailability,
    SweepBindings,
    HoverHit,
    PruneRoutes,
    IndexRoutes,
    PollInputReceivers,
    RelativeGeometry,
    Count
};

struct UiWorkMeasure {
    Serial calls {}, inclusive_ns {}, checked {}, changed {};
    void add(const UiWorkMeasure &other) {
        calls += other.calls;
        inclusive_ns += other.inclusive_ns;
        checked += other.checked;
        changed += other.changed;
    }
};
struct UiWorkSample {
    UiWorkMeasure stages[unsigned(UiWork::Count)] {};
    Serial dropped {};
};
auto work_label(UiWork stage) -> ref<str>;

class UiWorkProbes {
    friend class UiSession;
    friend class UiDocument;
    friend class EventRouter;
    probe::ProbeRecorder recorder_;
    UiWorkSample work_;
    static auto span(UiWorkProbes *probes, UiWork stage) {
        return probes ? probes->recorder_.span(probe::ProbeId::from_u32(rstd::u32(unsigned(stage))))
                      : probe::SpanGuard {};
    }
    auto counts(UiWork stage) -> UiWorkMeasure & { return work_.stages[unsigned(stage)]; }

  public:
    UiWorkProbes();
    UiWorkProbes(const UiWorkProbes &) = delete;
    // Drain only between advances; elapsed times include nested probes.
    auto take() -> Result<UiWorkSample, probe::ProbeError>;
};
} // namespace vui
