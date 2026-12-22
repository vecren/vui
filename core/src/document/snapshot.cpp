module vui;
import :document.snapshot;
import :document.interface;
import :document.memory;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {

UiChildren::UiChildren(Vec<UiId> ids) {
    if (!ids.is_empty())
        ids_ = Some(rstd::move(ids).into_arc());
}

auto UiChildren::from_owned(MemoryVector<UiId> ids) -> UiChildren {
    UiChildren result;
    if (!ids.is_empty())
        result.ids_ = Some(rstd::move(ids).into_arc());
    return result;
}

UiChildren::UiChildren(const UiChildren &other) : ids_(other.ids_ ? Some(other.ids_->clone()) : None<Storage>()) {}

auto UiChildren::operator=(const UiChildren &other) -> UiChildren & {
    if (this != &other)
        ids_ = other.ids_ ? Some(other.ids_->clone()) : None<Storage>();
    return *this;
}

auto ModifierHitGeometry::find(NodeStateKey role) const -> const ModifierHitRegion * {
    for (const auto &region : regions)
        if (region.role == role)
            return &region;
    return nullptr;
}

auto ModifierHitGeometry::inside_clips(Point local, usize count) const -> bool {
    for (usize index {}; index < count; ++index)
        if (!clips[index].clip.contains(clips[index].node_to_local.map(local)))
            return false;
    return true;
}

auto ModifierHitGeometry::contains(const ModifierHitRegion &region, Point host_local) const -> bool {
    const Rect bounds { 0, 0, region.size.width, region.size.height };
    return bounds.contains(region.node_to_local.map(host_local)) && inside_clips(host_local, region.enclosing_clips);
}

ModifierHitData::ModifierHitData(ModifierHitGeometry geometry)
    : value_(Some(Storage::make_in(detail::document_allocator(), rstd::move(geometry)))) {}

ModifierHitData::ModifierHitData(const ModifierHitData &other) : value_(other ? Some(other.value_->clone()) : None<Storage>()) {}

auto ModifierHitData::operator=(ModifierHitData other) -> ModifierHitData & {
    value_ = rstd::move(other.value_);
    return *this;
}

auto UiVisual::content_position(Point local) const -> Option<Point> {
    auto inverse = content_geometry.local_to_node.inverse();
    if (inverse.is_none())
        return None();
    auto point = inverse->map(local);
    return finite(point.x) && finite(point.y) ? Some(point) : None<Point>();
}

auto UiVisual::text_link_at(Point local) const -> Option<Serial> {
    if (text_links.links().is_empty())
        return None();
    const auto inverse = text_links_to_node().inverse();
    return inverse ? text_links.hit(inverse->map(local)) : None<Serial>();
}

void UpdateStats::add(UpdateStats other) {
    measurements += other.measurements;
    recordings += other.recordings;
    text_layouts += other.text_layouts;
    arrangements += other.arrangements;
    layout_passes += other.layout_passes;
    measure_cache_hits += other.measure_cache_hits;
    arrange_cache_hits += other.arrange_cache_hits;
    collected_nodes += other.collected_nodes;
    geometry_overrides += other.geometry_overrides;
    full_collect.add(other.full_collect);
}

auto UiUpdate::Data::get(UiId id) const -> const UiVisual * {
    if (!id.valid() || id.session != document)
        return nullptr;
    const auto *visual = nodes.get(id.slot);
    return visual && visual->id == id ? visual : nullptr;
}

auto UiUpdate::Data::order() const -> const Order & {
    return *tree->order.get_or_init([this] {
        Order result;
        result.slots.reserve(count);
        result.indices.reserve(count);
        auto visit = [&](auto &self, UiId id) -> void {
            const auto *visual = get(id);
            if (!visual || result.indices.insert(id.slot, result.slots.len()))
                rstd::panic("vui invalid snapshot topology");
            result.slots.push(Index(id.slot));
            for (auto child : visual->children)
                self(self, child);
        };
        if (root)
            visit(visit, *root);
        if (result.slots.len() != count)
            rstd::panic("vui invalid snapshot count");
        return result;
    });
}

UiUpdate::UiUpdate(Data data)
    : data_(rstd::sync::Arc<Data>::make_in(detail::document_allocator(), rstd::move(data))) {}

UiUpdate::UiUpdate(const UiUpdate &other) : data_(other.data_.clone()) {}

auto UiUpdate::operator=(const UiUpdate &other) -> UiUpdate & {
    if (this != &other)
        data_ = other.data_.clone();
    return *this;
}

auto UiUpdate::Visuals::operator[](usize index) const -> const UiVisual & {
    return *data_->nodes.get(data_->order().slots[index]);
}

auto UiUpdate::changes_from(const UiUpdate &base) const -> Option<Vec<UiId>> {
    const auto &next = *data_;
    const auto &previous = *base.data_;
    if (next.document != previous.document || next.full_epoch != previous.full_epoch)
        return None();
    Vec<UiId> nodes;
    next.nodes.diff(previous.nodes, [&](Index slot) {
        const auto *old = previous.nodes.get(slot);
        const auto *now = next.nodes.get(slot);
        if (old && (!now || old->id != now->id))
            nodes.push(UiId(old->id));
        if (now)
            nodes.push(UiId(now->id));
    });
    return Some(rstd::move(nodes));
}

auto UiUpdate::layout_rect(UiId id) const -> Result<Rect, UiError> {
    auto node = get(id);
    if (!node)
        return Err(UiError::InvalidId);
    return Ok(Rect(node->layout_rect));
}

auto UiUpdate::layout_slot(UiId id) const -> Result<Option<Rect>, UiError> {
    auto node = get(id);
    if (!node)
        return Err(UiError::InvalidId);
    return Ok(Option<Rect>(node->layout_slot));
}

auto UiUpdate::local_to_surface(UiId id) const -> Result<Transform, UiError> { return surface_transform(*this, id); }

auto UiUpdate::transform_to(UiId from, UiId to) const -> Result<Transform, UiError> {
    return between_transform(*this, from, to);
}

auto UiUpdate::content_to_surface(UiId id) const -> Result<Transform, UiError> {
    return content_surface_transform(*this, id);
}

auto UiUpdate::content_transform_to(UiId from, UiId to) const -> Result<Transform, UiError> {
    return between_content_transform(*this, from, to);
}

auto UiUpdate::map_point(UiId from, UiId to, Point point) const -> Result<Point, UiError> {
    auto transform = transform_to(from, to);
    if (transform.is_err())
        return Err(transform.unwrap_err());
    auto mapped = transform.unwrap().map(point);
    if (!finite(mapped.x) || !finite(mapped.y))
        return Err(UiError::InvalidValue);
    return Ok(mapped);
}

auto UiUpdate::visual_index(UiId id) const -> Option<usize> {
    if (!get(id))
        return None();
    auto index = data_->order().indices.get(id.slot);
    return index ? Some(usize(**index)) : None<usize>();
}

static auto painted_bounds(Rect layout, const DisplayList &content) -> Rect {
    if (auto extent = content.bounds(); extent.is_some()) {
        auto left = rstd::cmp::min(Scalar(0), extent->x), top = rstd::cmp::min(Scalar(0), extent->y);
        return { left, top, rstd::cmp::max(layout.width, extent->x + extent->width) - left, rstd::cmp::max(layout.height, extent->y + extent->height) - top };
    }
    return layout;
}

static auto extend_transformed_bounds(Rect &bounds, Rect source, Transform transform) -> bool {
    if (transform == Transform {})
        return true;
    auto left = bounds.x, top = bounds.y;
    auto right = bounds.x + bounds.width, bottom = bounds.y + bounds.height;
    const auto x1 = source.x + source.width, y1 = source.y + source.height;
    const Point corners[] { { source.x, source.y }, { x1, source.y }, { source.x, y1 }, { x1, y1 } };
    for (auto corner : corners) {
        const auto projected = transform.map(corner);
        if (!finite(projected.x) || !finite(projected.y))
            return false;
        left = rstd::cmp::min(left, projected.x);
        top = rstd::cmp::min(top, projected.y);
        right = rstd::cmp::max(right, projected.x);
        bottom = rstd::cmp::max(bottom, projected.y);
    }
    bounds = { left, top, right - left, bottom - top };
    return bounds.valid();
}

static auto same_text_links(const UiVisual &a, const UiVisual &b) -> bool {
    return a.text_links_revision == b.text_links_revision &&
           (!a.text_links_revision || (a.text_links == b.text_links && a.text_links_origin == b.text_links_origin &&
                                       a.content_geometry.local_to_node == b.content_geometry.local_to_node));
}

static auto same_hit_geometry(const UiVisual &a, const UiVisual &b) -> bool {
    const auto &p = a.properties, &q = b.properties;
    return a.hit_test_visible == b.hit_test_visible && a.enabled == b.enabled && a.hit_self == b.hit_self &&
           a.layout_bounds == b.layout_bounds && p.visible == q.visible && p.transform == q.transform &&
           a.child_space_transform() == b.child_space_transform() && p.clip == q.clip && p.layout_clip == q.layout_clip &&
           p.clip_transform == q.clip_transform && p.layout_clip_transform == q.layout_clip_transform &&
           a.stacking_children().same_storage(b.stacking_children()) && same_text_links(a, b) &&
           a.modifier_hit.same_storage(b.modifier_hit);
}

static auto same_visual(const UiVisual &a, const UiVisual &b) -> bool {
    return a.properties == b.properties && a.content.same_content(b.content) && a.children.same_storage(b.children) &&
           a.stacked_children.same_storage(b.stacked_children) && a.hit_test_visible == b.hit_test_visible &&
           a.enabled == b.enabled && a.focusable == b.focusable && a.parent == b.parent &&
           a.mount_generation == b.mount_generation && a.viewport == b.viewport && a.layout_bounds == b.layout_bounds &&
           a.layout_rect == b.layout_rect && a.layout_slot == b.layout_slot && a.hit_self == b.hit_self &&
           a.text_input_area == b.text_input_area && a.text_input_action == b.text_input_action &&
           a.content_geometry.size == b.content_geometry.size &&
           a.content_geometry.local_to_node == b.content_geometry.local_to_node && same_text_links(a, b) &&
           a.modifier_hit.same_storage(b.modifier_hit);
}

auto UiDocument::make_visual(UiId id, const Node &node, const Node *parent, bool include_geometry,
                             const UiVisual *previous, detail::DocumentVector<UiId> *inverse_changes) -> Result<UiVisual, UiError> {
    Transform placement;
    placement.tx = node.position.x;
    placement.ty = node.position.y;
    if (parent && !parent->modifiers.is_empty())
        placement = parent->modifier_content_transform * placement;
    auto clip = node.style.clip;
    bool viewport_clipped {};
    Transform clip_transform;
    Transform child_transform;
    if (node.viewport.is_some()) {
        const auto &viewport = **node.viewport;
        const auto offset = viewport.metrics.offset;
        child_transform.tx = -offset.x;
        child_transform.ty = -offset.y;
        if (viewport.options.clip_when_fits || viewport.metrics.maximum != Point {} || viewport.metrics.offset != Point {}) {
            viewport_clipped = true;
            const auto size = viewport.metrics.viewport;
            const auto padding = node.modifiers.is_empty() ? node.style.layout.padding : Scalar(0);
            clip = { true, { padding, padding, size.width, size.height }, 0 };
            if (!node.modifiers.is_empty()) {
                clip_transform = node.modifier_content_transform;
                child_transform.tx = -clip_transform.a * offset.x - clip_transform.c * offset.y;
                child_transform.ty = -clip_transform.b * offset.x - clip_transform.d * offset.y;
            }
        }
    }
    Rect layout_bounds { 0, 0, node.measured.width, node.measured.height };
    const auto recorded_bounds = painted_bounds(layout_bounds, node.content);
    auto content_bounds = recorded_bounds;
    detail::DocumentVector<GraphicsLayerSlot> layers { detail::document_allocator() };
    ModifierHitGeometry geometry;
    Transform layer_content_transform;
    bool layer_content_visible = true;
    for (usize index {}; index < node.modifiers.len(); ++index) {
        const auto &entry = node.modifiers[index];
        if (!entry.binding.alive())
            continue;
        if (include_geometry && (entry.input_position || entry.observe_layout || entry.content_clip.enabled)) {
            const auto inverse = (layer_content_transform * entry.local_to_node).inverse();
            if (!inverse)
                return Err(UiError::InvalidValue);
            if (entry.input_position || entry.observe_layout)
                geometry.regions.push({ entry.role, *inverse, entry.measured, geometry.clips.len(), entry.input_position, entry.desired, layer_content_visible });
            if (entry.content_clip.enabled)
                geometry.clips.push({ entry.content_clip, *inverse });
        }
        if (const auto &layer = entry.graphics_layer) {
            layers.push({ Index(index.to_primitive()), *layer });
            layer_content_transform = layer_content_transform * entry.graphics_mapping();
            layer_content_visible &= layer->opacity > 0;
            if (!extend_transformed_bounds(content_bounds, recorded_bounds, layer_content_transform))
                return Err(UiError::InvalidValue);
            if (include_geometry && layer->clip.enabled) {
                auto inverse = (layer_content_transform * entry.local_to_node).inverse();
                if (!inverse)
                    return Err(UiError::InvalidValue);
                geometry.clips.push({ layer->clip, *inverse });
            }
        }
    }
    auto style = effective_style(node);
    auto transform = node.layout_mapping == Transform {} ? placement * style.transform
                                                         : placement * node.layout_mapping * style.transform;
    RenderProperties properties { transform, content_bounds, clip, style.opacity, style.visible, node.layout_clip, style.content_tint, style.paint_color, node.layout_clip_transform, clip_transform, child_transform };
    properties.scroll_children = node.viewport.is_some();
    properties.animated_transform = node.animated.transform.is_some();
    properties.retain_children = node.viewport.is_some() || style.retain_draw_children;
    if (!layers.is_empty()) {
        properties.graphics_layers = GraphicsLayers::from_owned(rstd::move(layers));
        if (viewport_clipped) {
            properties.layer_viewport_clip = properties.clip;
            properties.clip = node.style.clip;
            properties.clip_transform = {};
        }
        properties.layer_layout_clip = properties.layout_clip;
        properties.layout_clip = {};
        properties.layout_clip_transform = {};
        if (include_geometry && (properties.layer_viewport_clip.enabled || properties.layer_layout_clip.enabled)) {
            auto inverse = (layer_content_transform * node.modifier_content_transform).inverse();
            if (!inverse)
                return Err(UiError::InvalidValue);
            if (properties.layer_viewport_clip.enabled)
                geometry.clips.push({ properties.layer_viewport_clip, *inverse });
            if (properties.layer_layout_clip.enabled)
                geometry.clips.push({ properties.layer_layout_clip, *inverse });
        }
    }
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
    UiVisual visual { id,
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
                      { node.position.x, node.position.y, node.measured.width, node.measured.height },
                      node.arranged_slot,
                      node.style.hit_self,
                      node.layout_has_text_input_area ? node.layout_text_input_area : node.style.text_input_area };
    visual.text_input_action = node.style.text_input_action;
    visual.layer_content_transform = layer_content_transform;
    visual.layer_content_visible = layer_content_visible;
    if (include_geometry) {
        visual.content_geometry = node.modifiers.is_empty()
                                      ? ModifierGeometry { node.measured, {} }
                                      : ModifierGeometry { node.modifier_content_size,
                                                           layer_content_transform * node.modifier_content_transform };
        if (!geometry.regions.is_empty() || !geometry.clips.is_empty()) {
            visual.modifier_hit = previous && previous->modifier_hit && previous->modifier_hit->same_geometry(geometry)
                                      ? previous->modifier_hit
                                      : ModifierHitData(rstd::move(geometry));
        }
        if (node.text) {
            const auto &text = **node.text;
            visual.text_links_revision = text.current_links_revision();
            if (visual.text_links_revision && !text.dirty && text.layout) {
                visual.text_links = text.link_projection;
                visual.text_links_origin = text_origin(node);
            }
        } else if (node.layout_text_links) {
            const auto &links = **node.layout_text_links;
            visual.text_links_revision = links.source_revision;
            visual.text_links = links.projection;
            visual.text_links_origin = links.origin;
        }
    }
    const bool reuse_children = previous && !changed_children_.contains(id.slot);
    visual.children = reuse_children ? previous->children : UiChildren::from_owned(node.children.clone());
    if (reuse_children && !stacking_changes_.contains(id.slot)) {
        visual.stacked_children = previous->stacked_children;
        return Ok(rstd::move(visual));
    }
    if (node.children.len() > usize(1)) {
        auto z_at = [&](usize index) {
            return resolve(node.children[index])->style.z_index;
        };
        auto previous = z_at(usize());
        for (usize i(1); i < node.children.len(); ++i) {
            const auto z = z_at(i);
            if (previous > z) {
                auto order = detail::DocumentVector<usize>::with_capacity_in(node.children.len(), detail::document_allocator());
                for (usize logical {}; logical < node.children.len(); ++logical)
                    order.push(usize(logical));
                rstd::slice_::sort_unstable_by(order.as_mut_slice().as_mut_ref(), [&](usize a, usize b) {
                    const auto left = z_at(a), right = z_at(b);
                    return left < right || (left == right && a < b);
                });
                auto stacked = detail::DocumentVector<UiId>::with_capacity_in(order.len(), detail::document_allocator());
                for (auto logical : order)
                    stacked.push(UiId(node.children[logical]));
                visual.stacked_children = UiChildren::from_owned(rstd::move(stacked));
                break;
            }
            previous = z;
        }
    }
    return Ok(rstd::move(visual));
}

void UiDocument::publish_input_transforms(slice<UiId> inverse_changes) {
    for (auto id : inverse_changes) {
        auto &node = *resolve(id);
        node.published_input_invertible = !node.published_input_invertible;
        invalidate_input_eligibility(id);
    }
}

auto UiDocument::collect(UiId id, const Node *parent, UiUpdate::Data &output, detail::DocumentVector<UiId> &inverse_changes,
                         detail::DocumentVector<UiId> *deferred_paint) -> Option<UiError> {
    ++stats_.collected_nodes;
    auto &node = *resolve(id);
    if (node.constraint_conflict)
        layout_diagnostics_.conflict(id, true);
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
    output.nodes.set(id.slot, rstd::move(visual));
    ++output.count;
    for (auto child : node.children) {
        auto error = collect(child, &node, output, inverse_changes, deferred_paint);
        if (error.is_some())
            return error;
    }
    return None();
}

auto UiDocument::update_impl(Size viewport, bool recording, detail::DocumentVector<UiId> &inverse_changes,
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
    } phase_guard { *this, phase_transaction };
    const bool viewport_changed = viewport != viewport_;
    if (viewport_changed) {
        viewport_ = viewport;
        visual_full_dirty_ = true;
        changed(true, root_);
    }
    paint_diagnostics_.clear();
    sweep_bindings();
    const auto *base = input_base_ ? &*input_base_->data_ : nullptr;
    if (base && !layout_dirty_ && base->layout_revision == layout_revision_ && base->revision == revision_ &&
        (!recording || base->recorded)) {
        return Ok(UiUpdate::Data { session_,
                                   revision_,
                                   root_,
                                   base->tree.clone(),
                                   stats_,
                                   layout_revision_,
                                   {},
                                   animation_time_,
                                   base->recorded,
                                   base->nodes,
                                   {},
                                   base->count,
                                   base->full_epoch,
                                   base->hit_revision,
                                   base->topology_revision });
    }
    const auto revision = revision_;
    const bool needed_layout = layout_dirty_;
    if (root_ && needed_layout) {
        CpuTimer layout(active_timings_ ? &active_timings_->layout : nullptr);
        layout_active_ = true;
        struct LayoutScope {
            bool &active;
            ~LayoutScope() { active = false; }
        } scope { layout_active_ };
        layout_diagnostics_.clear_failures();
        layout_work_ = 0;
        layout_subcomposition_staged_.clear();
        if (++layout_subcomposition_attempt_ == 0)
            rstd::panic("vui layout subcomposition attempts exhausted");
        for (Index pass {}; pass < 16; ++pass) {
            phase_transaction.repeated_layout = pass != 0;
            ++stats_.layout_passes;
            layout_again_ = false;
            layout_requester_ = None();
            auto error = [&] {
                layout_measuring_root_ = true;
                LayoutScope measuring { layout_measuring_root_ };
                return measure(*root_, { Some(viewport.width), Some(viewport.height), viewport.width, viewport.height });
            }();
            // Arrangement and collection can only see committed nodes.
            if (!layout_subcomposition_staged_.is_empty()) {
                for (auto host : layout_subcomposition_staged_)
                    dirty_measure(host);
                if (error.is_none())
                    error = Some(UiError::LayoutPending);
            }
            if (error.is_none())
                error = arrange(*root_, { 0, 0, viewport.width, viewport.height });
            apply_layout_requests();
            if (error.is_some())
                return Err(*error);
            if (!layout_again_) {
                layout_dirty_ = false;
                break;
            }
        }
        if (layout_dirty_) {
            layout_failure({ layout_requester_.is_some() ? *layout_requester_ : *root_, LayoutIssue::Limit, "layout"_str, "pass_limit"_str }, UiError::Limit);
            return Err(UiError::Limit);
        }
        if (layout_revision_ == ~Serial {})
            rstd::panic("vui layout revision exhausted");
        ++layout_revision_;
    } else if (needed_layout) {
        if (layout_revision_ == ~Serial {})
            rstd::panic("vui layout revision exhausted");
        ++layout_revision_;
        layout_dirty_ = false;
        layout_diagnostics_.clear();
    }
    const bool full = !base || viewport_changed || visual_full_dirty_ || base->root != root_;
    auto tree = !full ? base->tree.clone() : rstd::sync::Arc<UiUpdate::Tree>::make_in(detail::document_allocator());
    UiUpdate::Data output { session_, revision, root_, rstd::move(tree), {}, layout_revision_, {}, animation_time_, recording };
    if (base) {
        output.full_epoch = base->full_epoch;
        output.hit_revision = base->hit_revision;
        output.topology_revision = base->topology_revision;
    }
    bool topology = full, hit = full;
    detail::DocumentVector<UiId> deferred { detail::document_allocator() };
    CpuTimer collect_time(active_timings_ ? &active_timings_->collect : nullptr);
    if (full) {
        ++output.full_epoch;
        layout_diagnostics_.clear();
        if (root_) {
            full_reason = Some(!base              ? FullCollectReason::NoBase
                               : viewport_changed ? FullCollectReason::ViewportChanged
                               : needed_layout    ? FullCollectReason::LayoutDirty
                                                  : FullCollectReason::VisualFullDirty);
            stats_.full_collect.record(*full_reason, recording);
            if (auto error = collect(*root_, nullptr, output, inverse_changes, recording ? nullptr : &deferred))
                return Err(*error);
        }
    } else {
        output.nodes = base->nodes;
        output.count = base->count;
        layout_diagnostics_.clear_failures();
        for (auto id : input_changes_) {
            const auto *prior_slot = base->nodes.get(id.slot);
            auto node = resolve(id);
            if (!node || !mounted(id)) {
                layout_diagnostics_.conflict(id, false);
                if (prior_slot) {
                    output.nodes.erase(id.slot);
                    --output.count;
                    topology = true;
                }
                continue;
            }
            const auto *previous = prior_slot && prior_slot->id == id ? prior_slot : nullptr;
            if (!prior_slot)
                ++output.count;
            layout_diagnostics_.conflict(id, node->constraint_conflict);
            if (node->paint_dirty && !node->frozen_paint) {
                if (!recording)
                    deferred.push(UiId(id));
                else if (auto error = paint(id, *node); error.is_some())
                    return Err(*error);
            }
            auto built = make_visual(id, *node, node->parent ? resolve(*node->parent) : nullptr, true, previous, &inverse_changes);
            if (built.is_err())
                return Err(built.unwrap_err());
            auto visual = rstd::move(built).unwrap();
            topology |= !previous || previous->parent != visual.parent ||
                        previous->mount_generation != visual.mount_generation ||
                        !previous->children.same_storage(visual.children);
            hit |= !previous || !same_hit_geometry(*previous, visual);
            if (!previous || !same_visual(*previous, visual))
                output.nodes.set(id.slot, rstd::move(visual));
            if (recording)
                ++stats_.collected_nodes;
            else
                ++stats_.geometry_overrides;
        }
        for (auto id : deferred_paint_) {
            if (input_change_index_.contains_key(id.slot))
                continue;
            if (!recording) {
                deferred.push(UiId(id));
                continue;
            }
            auto &node = *resolve(id);
            if (node.paint_dirty)
                if (auto error = paint(id, node); error.is_some())
                    return Err(*error);
            auto visual = *input_base_->get(id);
            visual.content = node.content;
            const auto recorded_bounds = painted_bounds(visual.layout_bounds, visual.content);
            visual.properties.bounds = recorded_bounds;
            Transform layer_transform;
            for (const auto &entry : node.modifiers) {
                if (!entry.graphics_layer || !entry.binding.alive())
                    continue;
                layer_transform = layer_transform * entry.graphics_mapping();
                if (!extend_transformed_bounds(visual.properties.bounds, recorded_bounds, layer_transform))
                    return Err(UiError::InvalidValue);
            }
            output.nodes.set(id.slot, rstd::move(visual));
            ++stats_.collected_nodes;
        }
        if (topology)
            output.tree = rstd::sync::Arc<UiUpdate::Tree>::make_in(detail::document_allocator());
    }
    if (auto error = publish_phase_reads(phase_transaction); error.is_some())
        return Err(*error);
    if (topology)
        ++output.topology_revision;
    if (hit || topology)
        ++output.hit_revision;
    deferred_paint_ = rstd::move(deferred);
    output.recorded = deferred_paint_.is_empty();
    output.stats = stats_;
    return Ok(rstd::move(output));
}

auto UiDocument::input_snapshot(Size viewport, DiagnosticsOptions options) -> Result<InputSnapshot, UiError> {
    if (updating_ || !can_route())
        return Err(UiError::Routing);
    if (input_base_ && viewport == viewport_ && !layout_dirty_ && phase_invalidations_.is_empty() &&
        !binding_cleanup_pending() && frame_current(input_base_->revision()) &&
        input_base_->input_eligibility_revision() == input_eligibility_revision_) {
        input_stats_ = {};
        last_timings_ = None();
        return Ok(InputSnapshot(*input_base_));
    }
    auto base = update(viewport, options, false);
    input_stats_ = stats_;
    if (base.is_err())
        return Err(base.unwrap_err());
    return Ok(InputSnapshot(rstd::move(base).unwrap()));
}

auto UiDocument::update(Size viewport, DiagnosticsOptions options, bool recording) -> Result<UiUpdate, UiError> {
    if (updating_)
        return Err(UiError::Routing);
    updating_ = true;
    stats_ = {};
    UpdateTimings sample;
    active_timings_ = options.timings ? &sample : nullptr;
    CpuTimer timer(active_timings_ ? &sample.update : nullptr);
    detail::DocumentVector<UiId> inverse_changes { detail::document_allocator() };
    Option<FullCollectReason> full_reason;
    auto inspection = layout_inspection_.upgrade();
    inspection_ = inspection ? inspection->get() : nullptr;
    auto result = update_impl(viewport, recording, inverse_changes, full_reason);
    if (inspection_ && result)
        inspection_->publish();
    inspection_ = nullptr;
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
        (**collect_trace_)
            .record({ output.revision,
                      output.layout_revision,
                      base ? base->revision : 0,
                      base ? base->layout_revision : 0,
                      recording,
                      base && base->recorded,
                      *full_reason,
                      stats_.collected_nodes,
                      stats_.recordings,
                      {} });
    }
    publish_input_transforms(inverse_changes.as_slice());
    output.input_eligibility_revision = input_eligibility_revision_;
    output.timings = last_timings_;
    auto snapshot = UiUpdate(rstd::move(output));
    input_base_ = Some(UiUpdate(snapshot));
    visual_full_dirty_ = !frame_current(snapshot.revision());
    input_changes_.clear();
    if (!input_change_index_.is_empty())
        input_change_index_.clear();
    if (!changed_children_.is_empty())
        changed_children_.clear();
    if (!stacking_changes_.is_empty())
        stacking_changes_.clear();
    if (recording)
        publish_repaints();
    return Ok(rstd::move(snapshot));
}
template <class Read>
auto PaintedSubtree::capture(UiId id, usize node_limit, const Read &read) -> Result<PaintedSubtree, UiError> {
    PaintedSubtree snapshot;
    auto visit = [&](auto &self, UiId target, Option<Index> parent) -> Result<empty, UiError> {
        if (snapshot.entries_.len() >= node_limit)
            return Err(UiError::Limit);
        return read(target, [&](const UiVisual &entry) -> Result<empty, UiError> {
            // Image queries replay from owned data or a resident ticket. Live sources would resubscribe.
            if (entry.content.has_frame_queries()) {
                bool live {};
                entry.content.for_each_content_source([&](const ContentSource &) {
                    live = true;
                });
                if (live)
                    return Err(UiError::InvalidValue);
            }
            const auto index = Index(snapshot.entries_.len().to_primitive());
            snapshot.entries_.push({ entry.properties, entry.content, parent });
            for (auto child : entry.stacking_order()) {
                auto copied = self(self, child, Some(Index(index)));
                if (copied.is_err())
                    return copied;
            }
            return Ok(empty {});
        });
    };
    auto captured = visit(visit, id, None<Index>());
    if (captured.is_err())
        return Err(captured.unwrap_err());
    return Ok(rstd::move(snapshot));
}

auto UiUpdate::capture_painted_subtree(UiId id, PaintRoot root) const -> Result<PaintedSubtree, UiError> {
    const auto *node = get(id);
    if (!node)
        return Err(UiError::InvalidId);
    if (!data_->recorded || !node->layout_slot)
        return Err(UiError::LayoutPending);
    auto snapshot = PaintedSubtree::capture(id, data_->count, [&](UiId target, const auto &append) -> Result<empty, UiError> {
        const auto *entry = get(target);
        if (!entry)
            return Err(UiError::InvalidId);
        return append(*entry);
    });
    if (snapshot.is_err())
        return snapshot;
    auto &properties = snapshot->entries_[usize()].properties;
    if (root == PaintRoot::Local) {
        properties.transform = {};
        properties.opacity = 1;
        properties.animated_transform = false;
    } else if (node->parent) {
        const auto *parent = get(*node->parent);
        if (!parent)
            return Err(UiError::InvalidId);
        properties.transform = parent->properties.child_transform * properties.transform;
    }
    return snapshot;
}

auto UiDocument::capture_painted_subtree(UiId id, Index node_limit) -> Result<PaintedSubtree, UiError> {
    auto node = resolve(id);
    if (!node || !mounted(id))
        return Err(UiError::InvalidId);
    if (!node->arranged_slot)
        return Err(UiError::LayoutPending);
    return PaintedSubtree::capture(id, usize(node_limit), [&](UiId target, const auto &append) -> Result<empty, UiError> {
        const auto &entry_node = *resolve(target);
        const auto *parent = entry_node.parent ? resolve(*entry_node.parent) : nullptr;
        auto entry = make_visual(target, entry_node, parent, false);
        if (entry.is_err())
            return Err(entry.unwrap_err());
        if (target == id && parent && parent->viewport) {
            const auto offset = (*parent->viewport)->metrics.offset;
            const auto basis = parent->modifiers.is_empty() ? Transform {} : parent->modifier_content_transform;
            entry->properties.transform.tx -= basis.a * offset.x + basis.c * offset.y;
            entry->properties.transform.ty -= basis.b * offset.x + basis.d * offset.y;
        }
        return append(*entry);
    });
}

auto UiDocument::append_painted_subtree(UiId parent, PaintedSubtree snapshot) -> Result<UiId, UiError> {
    if (snapshot.entries_.is_empty())
        return Err(UiError::InvalidValue);
    detail::DocumentVector<UiId> nodes { detail::document_allocator() };
    nodes.reserve(snapshot.entries_.len());
    auto fail = [&](UiError error) -> Result<UiId, UiError> {
        if (!nodes.is_empty())
            (void)destroy(nodes[usize()]);
        return Err(error);
    };
    usize cursor {};
    for (usize i {}; i < snapshot.entries_.len(); ++i) {
        auto &entry = snapshot.entries_[i];
        NodeStyle style { .hit_test_visible = false, .enabled = false, .hit_self = false };
        auto made = create_from<Stack>(style, cursor);
        if (made.is_err())
            return fail(made.unwrap_err());
        auto id = made.unwrap();
        auto *node = resolve(id);
        node->content = rstd::move(entry.content);
        node->frozen_paint = Some(detail::document_box<RenderProperties>(entry.properties));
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
