export module vui:scene.visual;
import :memory;
import :document.interface;
import :scene.endpoint;
import :frame.types;
import :persistent_index;
using namespace rstd::prelude;

export namespace vui {
enum class PublishError { Busy,
                          ForeignDocument,
                          StaleUpdate,
                          WrongAcknowledgement,
                          Limit };
struct SceneBuildStats {
    Serial checked {}, operations {}, initial_scans {}, full_fallbacks {};
};
struct BuildTimings {
    Serial document {}, ui_revision {}, scene_session {}, base_revision {};
    CpuTiming build;
    Option<TransactionHeader> transaction;
    Option<PublishError> error;
};
class UiFrame {
    using Generations = detail::PersistentIndex<Serial, MemoryKind::Scene>;
    struct Data;
    rstd::sync::Arc<Data> data_;
    UiFrame(UiUpdate update, Generations generations, FramePlan plan);
    auto id(UiId node) const -> RenderId;
    friend class VisualBuilder;

  public:
    UiFrame(const UiFrame &other);
    auto operator=(const UiFrame &other) -> UiFrame &;
    UiFrame(UiFrame &&) noexcept;
    auto operator=(UiFrame &&) noexcept -> UiFrame &;
    ~UiFrame();
    auto plan() const -> FramePlan;
    auto identity() const -> FrameIdentity;
    auto surface() const -> SurfaceInfo;
    auto update() const -> const UiUpdate &;
    auto image(UiId node, Serial image_id) const -> Result<Option<FrameImage>, FrameError>;
    auto content(UiId node, Serial source_id) const -> Result<Option<FrameContent>, FrameError>;
};
class VisualBuilder {
    struct Published {
        UiUpdate update;
        UiFrame::Generations generations;
        Serial revision;
    };
    Serial session_, document_ {}, applied_revision_ {}, next_generation_ { 1 };
    Option<Published> applied_, pending_;
    Option<BuildTimings> last_timings_;
    SceneBuildStats last_work_;

    auto id(const Published &state, UiId ui) const -> RenderId {
        return { session_, ui.slot, *state.generations.get(ui.slot) };
    }
    auto children(const UiVisual &visual, const Published &state) const -> Children;
    static auto same_order(const UiVisual &a, const UiVisual &b) -> bool;

  public:
    explicit VisualBuilder(Serial session);
    auto applied_revision() const -> Serial { return applied_revision_; }
    auto pending() const -> bool { return pending_.is_some(); }
    auto render_id(UiId ui) const -> Option<RenderId>;
    auto frame(FramePlan plan) const -> Result<UiFrame, PublishError>;
    auto last_build_timings() const -> Option<BuildTimings> { return last_timings_; }
    auto last_build_stats() const -> SceneBuildStats { return last_work_; }
    auto build(UiUpdate update, DiagnosticsOptions options = {}) -> Result<RenderTransaction, PublishError>;

  private:
    auto build_impl(UiUpdate update) -> Result<RenderTransaction, PublishError>;

  public:
    auto acknowledge(const ApplyEvent &event) -> Result<empty, PublishError>;
};
} // namespace vui
