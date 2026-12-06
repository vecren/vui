export module vui:diagnostics.recompose;
import :types;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::compose {
// One outcome per checked scope. A visited scope was traversed without running its callback.
enum class RecomposeActivity { Visited,
                               Skipped,
                               Evaluated };
enum class RecomposeReason : unsigned {
    None = 0,
    NewScope = 1 << 0,
    ObservedState = 1 << 1,
    Explicit = 1 << 2,
    ParametersChanged = 1 << 3,
    LocalsChanged = 1 << 4,
    LazyActivation = 1 << 5,
    ContentChanged = 1 << 6,
    LazyRequest = 1 << 7,
};
inline auto recompose_reasons() -> slice<RecomposeReason> {
    static constexpr RecomposeReason reasons[] = {
        RecomposeReason::NewScope,
        RecomposeReason::ObservedState,
        RecomposeReason::Explicit,
        RecomposeReason::ParametersChanged,
        RecomposeReason::LocalsChanged,
        RecomposeReason::LazyActivation,
        RecomposeReason::ContentChanged,
        RecomposeReason::LazyRequest,
    };
    return slice<RecomposeReason>::from_array(reasons);
}
// Combined flags are enumerated with recompose_reasons() and has_reason().
inline auto recompose_reason_label(RecomposeReason reason) -> ref<str> {
    switch (reason) {
    case RecomposeReason::None:
        return "none"_str;
    case RecomposeReason::NewScope:
        return "new_scope"_str;
    case RecomposeReason::ObservedState:
        return "observed_state"_str;
    case RecomposeReason::Explicit:
        return "explicit"_str;
    case RecomposeReason::ParametersChanged:
        return "parameters_changed"_str;
    case RecomposeReason::LocalsChanged:
        return "locals_changed"_str;
    case RecomposeReason::LazyActivation:
        return "lazy_activation"_str;
    case RecomposeReason::ContentChanged:
        return "content_changed"_str;
    case RecomposeReason::LazyRequest:
        return "lazy_request"_str;
    }
    return "unknown"_str;
}
struct RecomposeTraceEntry {
    // The anchor identifies a scope for its lifetime, not across mounts or processes.
    Serial attempt {}, revision {}, anchor {};
    rstd::source_location source;
    RecomposeActivity activity {};
    RecomposeReason reason {};
    bool speculative {};
    auto has_reason(RecomposeReason flag) const -> bool {
        return (unsigned(reason) & unsigned(flag)) != 0;
    }
};
enum class LazySlotOrigin : unsigned {
    None,
    First,
    Prefetched,
    Retained,
    Recycled,
    Changed,
    Unchanged,
    Count,
};
enum class LazySlotCause {
    None,
    MissingInstance,
    NewDeclaration,
    WrapperCacheDisabled,
    WrapperCacheStale,
    WrapperCacheMiss,
    RecycleMarkerCleared,
    ParentPromoted,
    ScopeInvalidated,
    NestedRequest,
    LocalsChanged,
    Unknown,
};
struct LazySlotTraceEntry {
    rstd::source_location list, trigger;
    LazySlotOrigin origin {};
    LazySlotCause cause {};
    RecomposeReason reason {};
    bool reconciled {};
};
struct RecomposeTrace {
    Vec<RecomposeTraceEntry> entries;
    Serial omitted {};
    Vec<LazySlotTraceEntry> lazy_slots;
    Serial lazy_slots_omitted {};
};
}
