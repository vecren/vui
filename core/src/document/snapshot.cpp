module vui;
import :document.interface;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
static auto painted_bounds(Rect layout, const DisplayList &content) -> Rect {
    if (auto extent = content.bounds(); extent.is_some()) {
        auto left = rstd::cmp::min(Scalar(0), extent->x), top = rstd::cmp::min(Scalar(0), extent->y);
        return {left, top, rstd::cmp::max(layout.width, extent->x + extent->width) - left,
                rstd::cmp::max(layout.height, extent->y + extent->height) - top};
    }
    return layout;
}

auto UiDocument::make_visual(UiId id, const Node &node, const Node *parent, bool include_geometry,
                             const UiVisual *previous, Vec<UiId> *inverse_changes)
    -> Result<UiVisual, UiError> {
    Transform placement;
    placement.tx = node.position.x;
    placement.ty = node.position.y;
    if (parent && !parent->modifiers.is_empty())
        placement = parent->modifier_content_transform * placement;
    auto clip = node.style.clip;
    Transform clip_transform;
    Transform child_transform;
    if (node.viewport.is_some()) {
        const auto &viewport = **node.viewport;
        const auto offset = viewport.metrics.offset;
        child_transform.tx = -offset.x;
        child_transform.ty = -offset.y;
        if (viewport.options.clip_when_fits || viewport.metrics.maximum != Point{} || viewport.metrics.offset != Point{}) {
            const auto size = viewport.metrics.viewport;
            const auto padding = node.modifiers.is_empty() ? node.style.layout.padding : Scalar(0);
            clip = {true, {padding, padding, size.width, size.height}, 0};
            if (!node.modifiers.is_empty()) {
                clip_transform = node.modifier_content_transform;
                child_transform.tx = -clip_transform.a * offset.x - clip_transform.c * offset.y;
                child_transform.ty = -clip_transform.b * offset.x - clip_transform.d * offset.y;
            }
        }
    }
    Rect layout_bounds{0, 0, node.measured.width, node.measured.height};
    auto content_bounds = painted_bounds(layout_bounds, node.content);
    auto style = effective_style(node);
    auto transform = node.layout_mapping == Transform{} ? placement * style.transform
                                                        : placement * node.layout_mapping * style.transform;
    RenderProperties properties{transform,          content_bounds,    clip,
                                style.opacity,      style.visible,     node.layout_clip,
                                style.content_tint, style.paint_color, node.layout_clip_transform,
                                clip_transform,      child_transform};
    if (node.frozen_paint) {
        properties = **node.frozen_paint;
        properties.transform = transform * properties.transform;
        properties.opacity *= style.opacity;
        properties.visible = properties.visible && style.visible;
    }
    if (!properties.valid())
        return Err(UiError::InvalidValue);
    if (inverse_changes && properties.transform.is_invertible() != node.published_input_invertible)
        inverse_changes->push(UiId(id));
    UiVisual visual{id,
                    properties,
                    node.content,
                    {},
                    node.style.hit_test_visible,
                    node.style.enabled,
                    node.style.focusable,
                    node.parent,
                    node.mount_generation,
                    node.viewport.is_some() ? Some(ViewportMetrics((*node.viewport)->metrics))
                                            : None<ViewportMetrics>(),
                    layout_bounds,
                    {node.position.x, node.position.y, node.measured.width, node.measured.height},
                    node.arranged_slot,
                    node.style.hit_self,
                    node.layout_has_text_input_area ? node.layout_text_input_area : node.style.text_input_area};
    visual.text_input_action = node.style.text_input_action;
    if (include_geometry)
        visual.content_geometry = resolved_content_geometry(node);
    visual.children = previous ? previous->children : UiChildren(Vec<UiId>::from(node.children.as_slice()));
    if (previous) {
        bool stacking_changed{};
        for (auto changed : stacking_changes_)
            stacking_changed |= changed == id;
        if (!stacking_changed) {
            visual.stacked_children = previous->stacked_children;
            return Ok(rstd::move(visual));
        }
    }
    if (node.children.len() > usize(1)) {
        auto z_at = [&](usize index) { return resolve(node.children[index])->style.z_index; };
        auto previous = z_at(usize());
        for (usize i(1); i < node.children.len(); ++i) {
            const auto z = z_at(i);
            if (previous > z) {
                auto order = Vec<usize>::with_capacity(node.children.len());
                for (usize logical{}; logical < node.children.len(); ++logical)
                    order.push(usize(logical));
                rstd::slice_::sort_unstable_by(order.as_mut_slice().as_mut_ref(), [&](usize a, usize b) {
                    const auto left = z_at(a), right = z_at(b);
                    return left < right || (left == right && a < b);
                });
                Vec<UiId> stacked;
                stacked.reserve(node.children.len());
                for (auto logical : order)
                    stacked.push(UiId(node.children[logical]));
                visual.stacked_children = UiChildren(rstd::move(stacked));
                break;
            }
            previous = z;
        }
    }
    return Ok(rstd::move(visual));
}

void UiDocument::publish_input_transforms(const Vec<UiId> &inverse_changes) {
    for (auto id : inverse_changes) {
        auto &node = *resolve(id);
        node.published_input_invertible = !node.published_input_invertible;
        invalidate_input_eligibility(id);
    }
}

auto UiDocument::collect(UiId id, const Node *parent, UiUpdate::Tree &output, Vec<UiId> &inverse_changes, Index depth,
                         Vec<UiId> *deferred_paint) -> Option<UiError> {
    ++stats_.collected_nodes;
    if (depth >= depth_limit_)
        return Some(UiError::Limit);
    auto &node = *resolve(id);
    if (node.constraint_conflict)
        layout_diagnostics_.push(LayoutDiagnostic{id, LayoutIssue::ConstraintConflict});
    if (node.paint_dirty && !node.frozen_paint) {
        if (deferred_paint)
            deferred_paint->push(UiId(id));
        else if (auto error = paint(id, node); error.is_some())
            return error;
    }
    auto built = make_visual(id, node, parent, true, nullptr, &inverse_changes);
    if (built.is_err())
        return Some(built.unwrap_err());
    auto visual = rstd::move(built).unwrap();
    output.indices[usize(id.slot)] = static_cast<Index>(output.visuals.len().to_primitive());
    output.visuals.push(rstd::move(visual));
    for (auto child : node.children) {
        auto error = collect(child, &node, output, inverse_changes, depth + 1, deferred_paint);
        if (error.is_some())
            return error;
    }
    return None();
}

auto UiDocument::update_impl(Size viewport, bool recording, Vec<UiId> &inverse_changes,
                             Option<FullCollectReason> &full_reason) -> Result<UiUpdate::Data, UiError> {
    if (routing_ || animation_dispatching_ || subcomposition_dispatching_ ||
        (layout_active_ || painting_ || evaluating_ || editing_))
        return Err(UiError::Routing);
    if (!viewport.valid())
        return Err(UiError::InvalidValue);
    apply_phase_invalidations();
    phase_diagnostics_.clear();
    DocumentPhaseTransaction phase_transaction(phase_diagnostics_);
    phase_transaction_ = &phase_transaction;
    struct PhaseGuard {
        UiDocument &document;
        DocumentPhaseTransaction &transaction;
        ~PhaseGuard() {
            document.phase_transaction_ = nullptr;
            document.discard_phase_reads(transaction);
        }
    } phase_guard{*this, phase_transaction};
    const bool viewport_changed = viewport != viewport_;
    if (viewport_changed) {
        viewport_ = viewport;
        changed(true, root_);
    }
    paint_diagnostics_ = {};
    sweep_bindings();
    // An input-only snapshot may still have pending paint work at the same revision.
    const bool current_layout = input_base_ && !layout_dirty_ && input_base_->layout_revision() == layout_revision_;
    if (current_layout && input_base_->revision() == revision_ &&
        (!recording || input_base_->data_->recorded)) {
        const auto &base = *input_base_->data_;
        return Ok(UiUpdate::Data{session_, revision_, root_, base.tree.clone(), stats_, layout_revision_, {},
                                 animation_time_, base.recorded, base.overrides});
    }
    const auto revision = revision_;
    const auto animation_time = animation_time_;
    if (current_layout && !visual_full_dirty_ && recording) {
        const auto &base = *input_base_->data_;
        auto overrides = base.overrides;
        CpuTimer collect_time(active_timings_ ? &active_timings_->collect : nullptr);
        for (auto id : input_changes_) {
            const auto *previous = input_base_->get(id);
            if (!previous)
                continue;
            auto &node = *resolve(id);
            if (node.paint_dirty && !node.frozen_paint)
                if (auto error = paint(id, node); error.is_some())
                    return Err(*error);
            auto visual = make_visual(id, node, node.parent ? resolve(*node.parent) : nullptr, true, previous,
                                      &inverse_changes);
            if (visual.is_err())
                return Err(visual.unwrap_err());
            overrides.set(id.slot, visual.unwrap());
            ++stats_.collected_nodes;
        }
        for (auto id : deferred_paint_) {
            // An input-only full collect starts with no overrides. A later edit above may have painted this node.
            if (overrides.get(id.slot))
                continue;
            auto &node = *resolve(id);
            if (node.paint_dirty)
                if (auto error = paint(id, node); error.is_some())
                    return Err(*error);
            auto visual = *input_base_->get(id);
            visual.content = node.content;
            visual.properties.bounds = painted_bounds(visual.layout_bounds, visual.content);
            if (!visual.properties.bounds.valid())
                return Err(UiError::InvalidValue);
            overrides.set(id.slot, rstd::move(visual));
            ++stats_.collected_nodes;
        }
        if (auto error = publish_phase_reads(phase_transaction); error.is_some())
            return Err(*error);
        deferred_paint_.clear();
        return Ok(UiUpdate::Data{session_, revision, root_, base.tree.clone(), stats_, layout_revision_, {},
                                 animation_time, true, rstd::move(overrides)});
    }
    UiUpdate::Tree tree;
    Vec<UiId> deferred_paint;
    if (!layout_dirty_ && input_base_)
        tree.visuals.reserve(input_base_->visuals().len());
    tree.indices.reserve(slots_.len());
    for (usize i{}; i < slots_.len(); ++i)
        tree.indices.push(~Index{});
    if (root_.is_some()) {
        const bool needed_layout = layout_dirty_;
        if (needed_layout) {
            CpuTimer layout(active_timings_ ? &active_timings_->layout : nullptr);
            layout_active_ = true;
            struct LayoutScope {
                bool &active;
                ~LayoutScope() { active = false; }
            } scope{layout_active_};
            layout_diagnostics_ = {};
            layout_work_ = 0;
            for (Index pass{}; pass < 16; ++pass) {
                ++stats_.layout_passes;
                layout_again_ = false;
                layout_requester_ = None();
                auto error = measure(*root_, {Some(viewport.width), Some(viewport.height)}, 0);
                if (error.is_none())
                    error = arrange(*root_, {0, 0, viewport.width, viewport.height}, 0);
                apply_layout_requests();
                if (error.is_some())
                    return Err(*error);
                if (!layout_again_) {
                    layout_dirty_ = false;
                    break;
                }
            }
            if (layout_dirty_) {
                layout_failure(layout_requester_.is_some() ? *layout_requester_ : *root_, LayoutIssue::Limit,
                               UiError::Limit);
                return Err(UiError::Limit);
            }
            if (layout_revision_ == ~Serial{})
                rstd::panic("vui layout revision exhausted");
            ++layout_revision_;
        }
        layout_diagnostics_ = {};
        full_reason = Some([&] {
            if (!input_base_) return FullCollectReason::NoBase;
            if (viewport_changed) return FullCollectReason::ViewportChanged;
            if (needed_layout || input_base_->layout_revision() != layout_revision_) return FullCollectReason::LayoutDirty;
            if (visual_full_dirty_) return FullCollectReason::VisualFullDirty;
            return FullCollectReason::InputRequest;
        }());
        stats_.full_collect.record(*full_reason, recording);
        CpuTimer collect_time(active_timings_ ? &active_timings_->collect : nullptr);
        auto error = collect(*root_, nullptr, tree, inverse_changes, 0, recording ? nullptr : &deferred_paint);
        if (error.is_some())
            return Err(*error);
    }
    if (root_.is_none() && layout_dirty_) {
        if (layout_revision_ == ~Serial{})
            rstd::panic("vui layout revision exhausted");
        ++layout_revision_;
        layout_dirty_ = false;
        layout_diagnostics_ = {};
    }
    if (auto error = publish_phase_reads(phase_transaction); error.is_some())
        return Err(*error);
    deferred_paint_ = rstd::move(deferred_paint);
    return Ok(UiUpdate::Data{session_, revision, root_, rstd::sync::Arc<UiUpdate::Tree>::make(rstd::move(tree)),
                             stats_, layout_revision_, {}, animation_time, recording});
}

auto UiDocument::input_snapshot(Size viewport, DiagnosticsOptions options) -> Result<InputSnapshot, UiError> {
    if (updating_ || !can_route())
        return Err(UiError::Routing);
    apply_phase_invalidations();
    input_stats_ = {};
    sweep_bindings();
    if (layout_dirty_ || viewport != viewport_ || input_base_.is_none()) {
        auto base = update(viewport, options, false);
        input_stats_ = stats_;
        if (base.is_err())
            return Err(base.unwrap_err());
        auto frozen = rstd::move(base).unwrap();
        input_stats_ = frozen.stats();
        return Ok(InputSnapshot(rstd::move(frozen)));
    }
    Vec<UiVisual> changes;
    Vec<UiId> inverse_changes;
    last_timings_ = None();
    for (auto id : input_changes_) {
        auto node = resolve(id);
        if (!node || !mounted(id))
            continue;
        auto visual = make_visual(id, *node, node->parent ? resolve(*node->parent) : nullptr, true, input_base_->get(id),
                                  &inverse_changes);
        if (visual.is_err())
            return Err(visual.unwrap_err());
        changes.push(rstd::move(visual).unwrap());
        ++input_stats_.geometry_overrides;
    }
    publish_input_transforms(inverse_changes);
    return Ok(InputSnapshot(UiUpdate(*input_base_), rstd::move(changes), revision_, input_eligibility_revision_));
}

auto UiDocument::update(Size viewport, DiagnosticsOptions options, bool recording) -> Result<UiUpdate, UiError> {
    if (updating_)
        return Err(UiError::Routing);
    updating_ = true;
    stats_ = {};
    UpdateTimings sample;
    active_timings_ = options.timings ? &sample : nullptr;
    CpuTimer timer(active_timings_ ? &sample.update : nullptr);
    Vec<UiId> inverse_changes;
    Option<FullCollectReason> full_reason;
    auto result = update_impl(viewport, recording, inverse_changes, full_reason);
    timer.pause();
    active_timings_ = nullptr;
    updating_ = false;
    last_timings_ = None();
    if (options.timings) {
        sample.document = session_;
        sample.revision = revision_;
        sample.layout_revision = layout_revision_;
        sample.work = stats_;
        if (result.is_err())
            sample.error = Some(result.unwrap_err());
        last_timings_ = Some(sample);
    }
    if (result.is_err())
        return Err(result.unwrap_err());
    auto output = result.unwrap();
    if (collect_trace_ && full_reason) {
        const auto *base = input_base_ ? &*input_base_->data_ : nullptr;
        (**collect_trace_).record({output.revision, output.layout_revision, base ? base->revision : 0,
                                   base ? base->layout_revision : 0, recording, base && base->recorded,
                                   *full_reason, stats_.collected_nodes, stats_.recordings, {}});
    }
    publish_input_transforms(inverse_changes);
    output.input_eligibility_revision = input_eligibility_revision_;
    output.timings = last_timings_;
    auto snapshot = UiUpdate(rstd::move(output));
    input_base_ = Some(UiUpdate(snapshot));
    visual_full_dirty_ = snapshot.revision() != revision_;
    input_changes_.clear();
    stacking_changes_.clear();
    return Ok(rstd::move(snapshot));
}
auto UiDocument::capture_painted_subtree(UiId id, Index node_limit) -> Result<PaintedSubtree, UiError> {
    auto node = resolve(id);
    if (!node || !mounted(id))
        return Err(UiError::InvalidId);
    if (!node->arranged_slot)
        return Err(UiError::LayoutPending);
    if (!node_limit)
        return Err(UiError::Limit);
    PaintedSubtree snapshot;
    auto visit = [&](auto &self, UiId target, Option<Index> parent) -> Result<empty, UiError> {
        if (snapshot.entries_.len() >= usize(node_limit))
            return Err(UiError::Limit);
        const auto &entry_node = *resolve(target);
        auto visual = make_visual(target, entry_node, entry_node.parent ? resolve(*entry_node.parent) : nullptr,
                                  false);
        if (visual.is_err())
            return Err(visual.unwrap_err());
        auto entry = visual.unwrap();
        if (parent.is_none() && entry_node.parent) {
            const auto &parent_node = *resolve(*entry_node.parent);
            if (parent_node.viewport) {
                const auto offset = (*parent_node.viewport)->metrics.offset;
                const auto basis = parent_node.modifiers.is_empty() ? Transform{} : parent_node.modifier_content_transform;
                entry.properties.transform.tx -= basis.a * offset.x + basis.c * offset.y;
                entry.properties.transform.ty -= basis.b * offset.x + basis.d * offset.y;
            }
        }
        if (entry.content.has_frame_queries())
            return Err(UiError::InvalidValue);
        auto index = Index(snapshot.entries_.len().to_primitive());
        snapshot.entries_.push({entry.properties, rstd::move(entry.content), parent});
        for (auto child : entry.stacking_order()) {
            auto copied = self(self, child, Some(Index(index)));
            if (copied.is_err())
                return copied;
        }
        return Ok(empty{});
    };
    auto captured = visit(visit, id, None<Index>());
    if (captured.is_err())
        return Err(captured.unwrap_err());
    return Ok(rstd::move(snapshot));
}

auto UiDocument::append_painted_subtree(UiId parent, PaintedSubtree snapshot) -> Result<UiId, UiError> {
    if (snapshot.entries_.is_empty())
        return Err(UiError::InvalidValue);
    Vec<UiId> nodes;
    auto fail = [&](UiError error) -> Result<UiId, UiError> {
        if (!nodes.is_empty())
            (void)destroy(nodes[usize()]);
        return Err(error);
    };
    for (usize i{}; i < snapshot.entries_.len(); ++i) {
        auto &entry = snapshot.entries_[i];
        NodeStyle style{.hit_test_visible = false, .enabled = false, .hit_self = false};
        auto made = create<Stack>(style);
        if (made.is_err())
            return fail(made.unwrap_err());
        auto id = made.unwrap();
        auto *node = resolve(id);
        node->content = rstd::move(entry.content);
        node->frozen_paint = Some(Box<RenderProperties>::make(entry.properties));
        if (entry.parent) {
            auto attached = attach(nodes[usize(*entry.parent)], id);
            if (attached.is_err()) {
                (void)destroy(id);
                return fail(attached.unwrap_err());
            }
        }
        nodes.push(UiId(id));
    }
    auto root = nodes[usize()];
    auto attached = attach(parent, root);
    if (attached.is_err())
        return fail(attached.unwrap_err());
    return Ok(root);
}
} // namespace vui
