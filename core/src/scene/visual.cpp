module vui;
import :scene.visual;
import :memory;
using namespace rstd::prelude;

namespace vui {

struct UiFrame::Data {
    UiUpdate update;
    Generations generations;
    FramePlan plan;
};

UiFrame::UiFrame(UiFrame &&) noexcept = default;
auto UiFrame::operator=(UiFrame &&) noexcept -> UiFrame & = default;
UiFrame::~UiFrame() = default;

UiFrame::UiFrame(UiUpdate update, Generations generations, FramePlan plan)
    : data_(rstd::sync::Arc<Data>::make_in(memory_allocator(MemoryKind::Scene),
                                           Data { rstd::move(update), rstd::move(generations), rstd::move(plan) })) {}

auto UiFrame::id(UiId node) const -> RenderId {
    return { identity().scene_session, node.slot, *data_->generations.get(node.slot) };
}

UiFrame::UiFrame(const UiFrame &other) : data_(other.data_.clone()) {}

auto UiFrame::operator=(const UiFrame &other) -> UiFrame & {
    data_ = other.data_.clone();
    return *this;
}

auto UiFrame::plan() const -> FramePlan { return FramePlan(data_->plan); }

auto UiFrame::identity() const -> FrameIdentity { return data_->plan.identity(); }

auto UiFrame::surface() const -> SurfaceInfo { return data_->plan.surface(); }

auto UiFrame::update() const -> const UiUpdate & { return data_->update; }

auto UiFrame::content(UiId node, Serial source_id) const -> Result<Option<FrameContent>, FrameError> {
    if (!data_->update.get(node))
        return Ok(None<FrameContent>());
    return data_->plan.content(id(node), source_id);
}

auto VisualBuilder::children(const UiVisual &visual, const Published &state) const -> Children {
    const auto children = visual.stacking_order();
    auto result = MemoryVector<RenderId>::with_capacity_in(children.len(), memory_allocator(MemoryKind::Scene));
    for (auto child : children)
        result.push(id(state, child));
    return Children::from_owned(rstd::move(result));
}

auto VisualBuilder::same_order(const UiVisual &a, const UiVisual &b) -> bool {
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

VisualBuilder::VisualBuilder(Serial session) : session_(session) {}

auto VisualBuilder::render_id(UiId ui) const -> Option<RenderId> {
    if (applied_.is_none() || !applied_->update.get(ui))
        return None();
    return Some(id(*applied_, ui));
}

auto VisualBuilder::frame(FramePlan plan) const -> Result<UiFrame, PublishError> {
    auto identity = plan.identity();
    if (!applied_ || identity.scene_session != session_ || identity.scene_revision != applied_->revision ||
        identity.ui_revision != applied_->update.revision())
        return Err(PublishError::StaleUpdate);
    return Ok(UiFrame(UiUpdate(applied_->update), applied_->generations, rstd::move(plan)));
}

auto VisualBuilder::build(UiUpdate update, DiagnosticsOptions options) -> Result<RenderTransaction, PublishError> {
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

auto VisualBuilder::acknowledge(const ApplyEvent &event) -> Result<empty, PublishError> {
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

auto UiFrame::image(UiId node, Serial image_id) const -> Result<Option<FrameImage>, FrameError> {
    if (!data_->update.get(node))
        return Ok(None<FrameImage>());
    return data_->plan.image(id(node), image_id);
}

auto VisualBuilder::build_impl(UiUpdate update) -> Result<RenderTransaction, PublishError> {
    last_work_ = {};
    if (pending_)
        return Err(PublishError::Busy);
    if (document_ && document_ != update.document())
        return Err(PublishError::ForeignDocument);
    if (applied_ && update.revision() < applied_->update.revision())
        return Err(PublishError::StaleUpdate);
    if (applied_revision_ == ~Serial {})
        return Err(PublishError::Limit);
    document_ = update.document();
    Published next { rstd::move(update), applied_ ? applied_->generations : UiFrame::Generations {}, applied_revision_ + 1 };
    TransactionBuilder transaction({ session_, applied_revision_, next.revision, next.update.revision() });
    MemoryVector<const UiVisual *> creates { memory_allocator(MemoryKind::Scene) };
    using Parents = rstd::collections::HashMap<Index, const UiVisual *, rstd::hash::RandomState,
                                               ::alloc::collections::DefaultHashEqual<Index>,
                                               rstd::alloc::SharedAllocator>;
    auto parents = Parents::make_in(memory_allocator(MemoryKind::Scene));
    auto destroy = [&](const UiVisual &old) {
        transaction.destroy(id(*applied_, old.id));
        ++last_work_.operations;
    };
    auto inspect = [&](const UiVisual *old, const UiVisual *now) {
        ++last_work_.checked;
        if (old && (!now || old->mount_generation != now->mount_generation))
            destroy(*old);
        if (!now) {
            if (old)
                next.generations.erase(old->id.slot);
            return;
        }
        if (!old || old->mount_generation != now->mount_generation) {
            creates.emplace_back(now);
            // A remounted child can keep its UiId and its parent's original children array.
            if (old && now->parent && old->parent == now->parent) {
                const auto *a = applied_->update.get(*now->parent);
                const auto *b = next.update.get(*now->parent);
                if (a && b && a->mount_generation == b->mount_generation)
                    parents.insert(b->id.slot, b);
            }
            return;
        }
        auto render = id(next, now->id);
        if (old->properties != now->properties) {
            transaction.properties(render, now->properties);
            ++last_work_.operations;
        }
        if (!old->content.same_content(now->content)) {
            transaction.content(render, now->content);
            ++last_work_.operations;
        }
        if (!same_order(*old, *now))
            parents.insert(now->id.slot, now);
    };
    auto changes = applied_ ? next.update.changes_from(applied_->update) : None<Vec<UiId>>();
    if (changes) {
        for (auto ui : *changes)
            inspect(applied_->update.get(ui), next.update.get(ui));
    } else {
        if (applied_) {
            ++last_work_.full_fallbacks;
            for (const auto &old : applied_->update.visuals()) {
                ++last_work_.checked;
                if (!next.update.get(old.id)) {
                    destroy(old);
                    next.generations.erase(old.id.slot);
                }
            }
        } else {
            ++last_work_.initial_scans;
        }
        for (const auto &now : next.update.visuals())
            inspect(applied_ ? applied_->update.get(now.id) : nullptr, &now);
    }
    // Resolve edges only after every replacement has its new generation.
    for (auto node : creates) {
        if (next_generation_ == ~Serial {})
            return Err(PublishError::Limit);
        next.generations.set(node->id.slot, next_generation_++);
    }
    for (auto node : creates) {
        transaction.create(id(next, node->id), node->properties, node->content, children(*node, next));
        ++last_work_.operations;
    }
    auto updates = parents.values();
    while (auto parent = updates.next()) {
        const auto &node = ***parent;
        transaction.children(id(next, node.id), children(node, next));
        ++last_work_.operations;
    }
    auto root = [&](const Published &state) -> Option<RenderId> {
        auto ui = state.update.root();
        return ui ? Some(id(state, *ui)) : None<RenderId>();
    };
    const auto next_root = root(next);
    if (!applied_ || root(*applied_) != next_root) {
        transaction.root(next_root);
        ++last_work_.operations;
    }
    pending_ = Some(rstd::move(next));
    return Ok(rstd::move(transaction).finish());
}
}
