export module vui:diagnostics.collect;
import :types;
import rstd;
using namespace rstd::prelude;

export namespace vui {
enum class FullCollectReason { NoBase,
                               ViewportChanged,
                               LayoutDirty,
                               VisualFullDirty,
                               UnrecordedBase,
                               InputRequest };
auto collect_label(FullCollectReason reason) -> ref<str>;

struct FullCollectStats {
    Serial no_base {}, viewport_changed {}, layout_dirty {}, visual_full_dirty {}, unrecorded_base {}, input_request {};
    // Subset of the traversals above that did not record paint.
    Serial input_only {};
    void record(FullCollectReason reason, bool recording);
    auto total() const -> Serial {
        return no_base + viewport_changed + layout_dirty + visual_full_dirty + unrecorded_base + input_request;
    }
    void add(const FullCollectStats &other) {
        no_base += other.no_base;
        viewport_changed += other.viewport_changed;
        layout_dirty += other.layout_dirty;
        visual_full_dirty += other.visual_full_dirty;
        unrecorded_base += other.unrecorded_base;
        input_request += other.input_request;
        input_only += other.input_only;
    }
};
struct LayoutDirtyOrigin {
    UiId node {};
    const char *operation { "initial_or_unknown" }, *modifier { "" };
    rstd::source_location element, component;
};
struct FullCollectSample {
    Serial revision {}, layout_revision {}, base_revision {}, base_layout_revision {};
    bool recording {}, base_recorded {};
    FullCollectReason reason;
    Serial nodes {}, paints {};
    LayoutDirtyOrigin origin;
};

struct FullCollectBatch {
    Vec<FullCollectSample> samples;
    Serial dropped {};
};

class UiCollectTrace {
    friend class UiDocument;
    struct Source {
        UiId id {};
        rstd::source_location element, component;
    };
    Vec<Source> sources_;
    FullCollectBatch batch_;
    LayoutDirtyOrigin pending_;

    void mark_dirty(Option<UiId> target, const char *operation, const char *modifier);
    void record(FullCollectSample sample);

  public:
    void set_source(UiId id, rstd::source_location element, rstd::source_location component);
    // Replaces the previous batch and reuses its storage. Drain between document updates.
    void drain_into(FullCollectBatch &out);
};
} // namespace vui

export namespace rstd {
template <>
struct Impl<fmt::Display, vui::FullCollectSample> : ImplBase<vui::FullCollectSample> {
    auto fmt(fmt::Formatter &f) const -> bool;
};
template <>
struct Impl<fmt::Display, vui::FullCollectStats> : ImplBase<vui::FullCollectStats> {
    auto fmt(fmt::Formatter &f) const -> bool;
};
} // namespace rstd
