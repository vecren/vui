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
    struct Data {
        UiUpdate update;
        Generations generations;
        FramePlan plan;
    };
    rstd::sync::Arc<Data> data_;
    UiFrame(UiUpdate update, Generations generations, FramePlan plan)
        : data_(rstd::sync::Arc<Data>::make_in(memory_allocator(MemoryKind::Scene),
                                              Data { rstd::move(update), rstd::move(generations), rstd::move(plan) })) {}
    auto id(UiId node) const -> RenderId {
        return { identity().scene_session, node.slot, *data_->generations.get(node.slot) };
    }
    friend class VisualBuilder;

  public:
    UiFrame(const UiFrame &other) : data_(other.data_.clone()) {}
    auto operator=(const UiFrame &other) -> UiFrame & {
        data_ = other.data_.clone();
        return *this;
    }
    UiFrame(UiFrame &&) = default;
    auto operator=(UiFrame &&) -> UiFrame & = default;
    auto plan() const -> FramePlan { return FramePlan(data_->plan); }
    auto identity() const -> FrameIdentity { return data_->plan.identity(); }
    auto surface() const -> SurfaceInfo { return data_->plan.surface(); }
    auto update() const -> const UiUpdate & { return data_->update; }
    auto image(UiId node, Serial image_id) const -> Result<Option<FrameImage>, FrameError>;
    auto content(UiId node, Serial source_id) const -> Result<Option<FrameContent>, FrameError> {
        if (!data_->update.get(node))
            return Ok(None<FrameContent>());
        return data_->plan.content(id(node), source_id);
    }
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
    auto children(const UiVisual &visual, const Published &state) const -> Children {
        const auto children = visual.stacking_order();
        auto result = MemoryVector<RenderId>::with_capacity_in(children.len(), memory_allocator(MemoryKind::Scene));
        for (auto child : children)
            result.push(id(state, child));
        return Children::from_owned(rstd::move(result));
    }
    static auto same_order(const UiVisual &a, const UiVisual &b) -> bool {
        if (a.stacking_children().same_storage(b.stacking_children()))
            return true;
        const auto first = a.stacking_order();
        const auto second = b.stacking_order();
        if (first.len() != second.len())
            return false;
        for (usize i {}; i < first.len(); ++i)
            if (first[i] != second[i])
                return false;
        return true;
    }

  public:
    explicit VisualBuilder(Serial session) : session_(session) {}
    auto applied_revision() const -> Serial { return applied_revision_; }
    auto pending() const -> bool { return pending_.is_some(); }
    auto render_id(UiId ui) const -> Option<RenderId> {
        if (applied_.is_none() || !applied_->update.get(ui))
            return None();
        return Some(id(*applied_, ui));
    }
    auto frame(FramePlan plan) const -> Result<UiFrame, PublishError> {
        auto identity = plan.identity();
        if (!applied_ || identity.scene_session != session_ || identity.scene_revision != applied_->revision ||
            identity.ui_revision != applied_->update.revision())
            return Err(PublishError::StaleUpdate);
        return Ok(UiFrame(UiUpdate(applied_->update), applied_->generations, rstd::move(plan)));
    }
    auto last_build_timings() const -> Option<BuildTimings> { return last_timings_; }
    auto last_build_stats() const -> SceneBuildStats { return last_work_; }
    auto build(UiUpdate update, DiagnosticsOptions options = {}) -> Result<RenderTransaction, PublishError> {
        BuildTimings sample { update.document(), update.revision(), session_, applied_revision_, {}, {}, {} };
        CpuTimer timer(options.timings ? &sample.build : nullptr);
        auto result = build_impl(rstd::move(update));
        timer.pause();
        last_timings_ = None();
        if (result.is_err()) {
            auto error = result.unwrap_err();
            sample.error = Some(error);
            if (options.timings)
                last_timings_ = Some(sample);
            return Err(error);
        }
        auto transaction = result.unwrap();
        sample.transaction = Some(transaction.header());
        if (options.timings)
            last_timings_ = Some(sample);
        return Ok(rstd::move(transaction));
    }

  private:
    auto build_impl(UiUpdate update) -> Result<RenderTransaction, PublishError>;

  public:
    auto acknowledge(const ApplyEvent &event) -> Result<empty, PublishError> {
        if (pending_.is_none())
            return Err(PublishError::WrongAcknowledgement);
        Serial session {}, revision {}, ui_revision {};
        if (event.is_Applied()) {
            const auto &applied = event.as_Applied().value;
            session = applied.session;
            revision = applied.revision;
            ui_revision = applied.ui_revision;
        } else {
            auto header = event.is_Rejected() ? event.as_Rejected().header : event.as_Cancelled().header;
            session = header.session;
            revision = header.revision;
            ui_revision = header.ui_revision;
        }
        if (session != session_ || revision != pending_->revision || ui_revision != pending_->update.revision())
            return Err(PublishError::WrongAcknowledgement);
        if (event.is_Applied()) {
            applied_revision_ = revision;
            applied_ = pending_.take();
        } else
            pending_ = None();
        return Ok(empty {});
    }
};
} // namespace vui
