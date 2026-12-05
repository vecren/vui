module vui;
import :diagnostics.work;
import rstd.bench;
using namespace rstd::prelude;
using namespace rstd::literals;
namespace bench_probe = rstd::bench::probe;

namespace vui {
auto work_label(UiWork stage) -> ref<str> {
    static constexpr ref<str> labels[] { "advance"_str,
                                         "settle"_str,
                                         "settle_input"_str,
                                         "synchronize"_str,
                                         "availability.pointer"_str,
                                         "availability.input"_str,
                                         "availability.focus"_str,
                                         "bindings.sweep"_str,
                                         "hover.hit"_str,
                                         "routes.prune"_str,
                                         "routes.index"_str,
                                         "input.poll_receivers"_str,
                                         "geometry.relative"_str };
    static_assert(sizeof(labels) / sizeof(labels[0]) == unsigned(UiWork::Count));
    return labels[unsigned(stage)];
}

UiWorkProbes::UiWorkProbes()
    : recorder_([] {
          auto registry = bench_probe::ProbeRegistry::new_();
          for (unsigned i {}; i < unsigned(UiWork::Count); ++i)
              registry.register_probe(work_label(UiWork(i))).unwrap();
          return bench_probe::ProbeSession::new_(rstd::move(registry).freeze()).recorder();
      }()) {}

auto UiWorkProbes::take() -> Result<UiWorkSample, bench_probe::ProbeError> {
    auto batch = recorder_.drain();
    if (!batch)
        return Err(batch.unwrap_err());
    auto sample = rstd::exchange(work_, UiWorkSample {});
    for (const auto &span : batch->samples()) {
        auto &stage = sample.stages[span.probe.value.to_primitive()];
        ++stage.calls;
        stage.inclusive_ns += span.elapsed.as_nanos().to_primitive();
    }
    sample.dropped = batch->dropped_samples().to_primitive();
    recorder_.recycle(batch.unwrap()).unwrap();
    return Ok(sample);
}
} // namespace vui
