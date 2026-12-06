module vui;
import :scene.visual;
import :memory;
using namespace rstd::prelude;

namespace vui {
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
