module vui;
import :document.interface;
import :document.memory;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
auto UiDocument::binding_cleanup_pending() const -> bool {
    if (!disconnected_nodes_.is_empty() || (!bindings_.open() && !bindings_closed_swept_))
        return true;
    for (auto id : weak_binding_nodes_) {
        auto node = resolve(id);
        if (!node || (node->layout_binding && !node->layout_binding->alive()) ||
            (node->paint_binding && !node->paint_binding->alive()))
            return true;
        for (const auto &entry : node->modifiers)
            if (!entry.binding.alive())
                return true;
    }
    return false;
}

void UiDocument::sweep_bindings() {
    if (!binding_check_pending())
        return;
    auto work = UiWorkProbes::span(active_work_probes_, UiWork::SweepBindings);
    auto counts = active_work_probes_ ? &active_work_probes_->counts(UiWork::SweepBindings) : nullptr;
    auto pending = rstd::exchange(disconnected_nodes_, decltype(disconnected_nodes_)::make_in(detail::document_allocator()));
    auto sweep = [&](UiId id) {
        if (counts)
            ++counts->checked;
        auto value = resolve(id);
        if (!value)
            return false;
        auto &node = *value;
        bool modifiers_changed {}, poll {};
        for (usize i {}; i < node.modifiers.len();) {
            if (node.modifiers[i].binding.alive()) {
                poll |= node.modifiers[i].binding.requires_poll();
                ++i;
                continue;
            }
            node.modifiers.remove(i);
            modifiers_changed = true;
        }
        if (modifiers_changed) {
            node.paint_dirty = true;
            changed(true, Some(id));
        }
        bool cleaned = modifiers_changed;
        if (node.layout_binding.is_some() && !node.layout_binding->alive()) {
            cleaned = true;
            reset_layout_relations(node);
            node.layout_strategy = None();
            node.layout_binding = None();
            changed(true, Some(id));
        } else if (node.layout_binding)
            poll |= node.layout_binding->requires_poll();
        if (node.paint_binding.is_some() && !node.paint_binding->alive()) {
            cleaned = true;
            node.painter = None();
            node.paint_binding = None();
            node.paint_dirty = true;
            changed(false, Some(id));
        } else if (node.paint_binding)
            poll |= node.paint_binding->requires_poll();
        if (counts && cleaned)
            ++counts->changed;
        return poll;
    };
    if (!bindings_.open() && !bindings_closed_swept_) {
        bindings_closed_swept_ = true;
        weak_binding_nodes_.clear();
        for (usize i {}; i < slots_.len(); ++i)
            if (slots_[i].node)
                sweep({ session_, Index(i.to_primitive()), slots_[i].generation });
        return;
    }
    weak_binding_nodes_.retain([&](UiId id) {
        auto queued = pending.get(id.slot);
        if (queued && **queued == id)
            pending.remove(id.slot);
        return sweep(id);
    });
    auto nodes = pending.values();
    while (auto id = nodes.next())
        sweep(**id);
}

void UiDocument::track_binding(UiId id, const BindingGuard &guard) {
    guard.notify_disconnect([this, id] {
        if (resolve(id))
            disconnected_nodes_.insert(id.slot, UiId(id));
    });
    // Bare Weak has no expiration notification. Its receiver can die before its Binding.
    if (!guard.requires_poll())
        return;
    for (auto node : weak_binding_nodes_)
        if (node == id)
            return;
    weak_binding_nodes_.push(UiId(id));
}

auto UiDocument::acquire_read() -> Result<ReadScope, UiError> {
    if (!can_route())
        return Err(UiError::Routing);
    evaluating_ = true;
    return Ok(ReadScope(*this));
}

auto UiDocument::acquire_layout_read() -> Result<ReadScope, UiError> {
    if (!layout_measuring_root_ || routing_ || draining_ || animation_dispatching_ || painting_ || evaluating_ || editing_)
        return Err(UiError::Routing);
    evaluating_ = true;
    return Ok(ReadScope(*this));
}

UiDocument::~UiDocument() {
    bindings_.close();
    clear_phase_observations();
}

auto UiDocument::acquire_route() -> Result<RouteScope, UiError> {
    if (!can_route())
        return Err(UiError::Routing);
    routing_ = true;
    return Ok(RouteScope(*this));
}

auto UiDocument::cancel_mutations() -> Result<Vec<MutationResult>, UiError> {
    if (routing_ || draining_ || animation_dispatching_ || (layout_active_ || painting_ || evaluating_ || editing_))
        return Err(UiError::Routing);
    auto pending = rstd::exchange(mutations_, detail::DocumentVector<Box<Mutation>>(detail::document_allocator()));
    apply_phase_invalidations();
    Vec<MutationResult> results;
    for (const auto &mutation : pending)
        results.push({ mutation->id, Some(UiError::Cancelled) });
    return Ok(rstd::move(results));
}

auto UiDocument::flush_mutations(MutationReporting reporting) -> Result<Vec<MutationResult>, UiError> {
    if (routing_ || draining_ || animation_dispatching_ || (layout_active_ || painting_ || evaluating_ || editing_))
        return Err(UiError::Routing);
    apply_phase_invalidations();
    draining_ = true;
    auto pending = rstd::exchange(mutations_, detail::DocumentVector<Box<Mutation>>(detail::document_allocator()));
    Vec<MutationResult> results;
    for (auto &mutation : pending) {
        auto result = mutation->apply(*this);
        if (result.is_err())
            results.push({ mutation->id, Some(result.unwrap_err()) });
        else if (reporting == MutationReporting::All)
            results.push({ mutation->id, {} });
    }
    draining_ = false;
    return Ok(rstd::move(results));
}
} // namespace vui
