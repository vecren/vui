module vui;
import :semantics;
import :document.memory;
import :document.reveal;
import :document.snapshot;
import :node.state;
import :input.scopes;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
namespace {
constexpr auto long_press_action = semantics_action_mask(SemanticsAction::LongPress);
constexpr auto focus_action = semantics_action_mask(SemanticsAction::Focus);

auto same_text(const Option<String> &a, const Option<String> &b) -> bool {
    return a.is_some() == b.is_some() && (!a || a->as_str() == b->as_str());
}

void apply_patch(SemanticsProperties &to, const SemanticsPatch &from) {
    if (from.role)
        to.role = *from.role;
    if (from.label)
        to.label = from.label->clone();
    if (from.value)
        to.value = from.value->clone();
    to.actions |= from.actions;
    to.merge_descendants |= from.merge_descendants;
    if (from.checked)
        to.checked = from.checked;
    if (from.collection)
        to.collection = from.collection;
    if (from.exclude_subtree)
        to.exclude_subtree = *from.exclude_subtree;
    if (from.progress)
        to.progress = from.progress;
    if (from.indeterminate)
        to.indeterminate = *from.indeterminate;
    if (from.selected)
        to.selected = from.selected;
    if (from.collection_position)
        to.collection_position = from.collection_position;
    if (from.password)
        to.password = *from.password;
    if (from.expanded)
        to.expanded = from.expanded;
    if (from.live_region)
        to.live_region = *from.live_region;
    if (from.long_press_label)
        to.long_press_label = from.long_press_label->clone();
}

struct SemanticsContribution {
    NodeStateKey role;
    SemanticsPatch patch;
    SemanticsMerge merge;
};

struct ResolvedSemantics {
    SemanticsProperties properties;
    bool clear_descendants {};
    bool described { true };
};

struct StoredSemantics {
    Option<SemanticsProperties> defaults, custom;
    BindingGuard long_press;
    bool long_press_enabled {};
    detail::DocumentVector<SemanticsContribution> modifiers { detail::document_allocator() };
    detail::DocumentVector<NodeStateKey> modifier_order { detail::document_allocator() };

    void apply_long_press(SemanticsProperties &properties) const {
        if (long_press.alive()) {
            properties.actions &= ~long_press_action;
            if (long_press_enabled)
                properties.actions |= long_press_action;
        }
    }

    auto resolve() const -> Option<ResolvedSemantics> {
        Option<ResolvedSemantics> resolved;
        const auto &native = custom ? custom : defaults;
        if (native) {
            auto properties = native->clone();
            apply_long_press(properties);
            resolved = Some(ResolvedSemantics { rstd::move(properties) });
        }
        for (auto i = modifier_order.len(); i > usize(); --i) {
            for (const auto &modifier : modifiers) {
                if (modifier.role != modifier_order[i - usize(1)])
                    continue;
                if (!resolved || modifier.merge != SemanticsMerge::Merge) {
                    const auto clear_descendants = modifier.merge == SemanticsMerge::ClearAndSet ||
                                                   (resolved && resolved->clear_descendants);
                    resolved = Some(ResolvedSemantics {
                        .clear_descendants = clear_descendants,
                        .described = modifier.merge != SemanticsMerge::ClearAndSet,
                    });
                }
                apply_patch(resolved->properties, modifier.patch);
                if (!resolved->described)
                    resolved->described = modifier.patch != SemanticsPatch {};
                if (modifier.merge == SemanticsMerge::Replace && !resolved->clear_descendants)
                    apply_long_press(resolved->properties);
                break;
            }
        }
        if (resolved) {
            auto &properties = resolved->properties;
            if (properties.role == SemanticsRole::ProgressBar)
                properties.actions &= focus_action;
            properties.password |= defaults && defaults->password;
            if (properties.password)
                properties.value = {};
        }
        return resolved;
    }
};

auto semantics_key() -> NodeStateKey { return NodeStateKey::of<Semantics>(); }

auto equal_properties(const SemanticsProperties &a, const SemanticsProperties &b) -> bool {
    return a.role == b.role && a.label.as_str() == b.label.as_str() && a.value.as_str() == b.value.as_str() &&
           a.actions == b.actions && a.merge_descendants == b.merge_descendants && a.checked == b.checked &&
           a.collection == b.collection && a.exclude_subtree == b.exclude_subtree && a.progress == b.progress &&
           a.indeterminate == b.indeterminate && a.selected == b.selected &&
           a.collection_position == b.collection_position && a.password == b.password && a.expanded == b.expanded &&
           a.live_region == b.live_region && a.long_press_label.as_str() == b.long_press_label.as_str();
}

auto valid_progress(const SemanticsProgress &progress) -> bool {
    return finite(progress.minimum) && finite(progress.maximum) && progress.minimum < progress.maximum &&
           (!progress.value ||
            (finite(*progress.value) && *progress.value >= progress.minimum && *progress.value <= progress.maximum));
}

auto valid_description(SemanticsRole role, SemanticsLiveRegion live_region, unsigned actions,
                       const Option<SemanticsProgress> &progress) -> bool {
    constexpr auto valid_actions = long_press_action * 2u - 1u;
    const auto allowed_actions = role == SemanticsRole::ProgressBar ? focus_action : valid_actions;
    return static_cast<unsigned>(role) <= static_cast<unsigned>(SemanticsRole::Toolbar) &&
           static_cast<unsigned>(live_region) <= static_cast<unsigned>(SemanticsLiveRegion::Assertive) &&
           !(actions & ~allowed_actions) && (!progress || valid_progress(*progress));
}

auto map_bounds(Rect rect, Transform transform) -> Rect {
    auto origin = transform.map({ rect.x, rect.y });
    auto end_x = transform.map({ rect.x + rect.width, rect.y });
    auto end_y = transform.map({ rect.x, rect.y + rect.height });
    auto opposite = transform.map({ rect.x + rect.width, rect.y + rect.height });
    for (auto corner : { origin, end_x, end_y, opposite })
        if (!finite(corner.x) || !finite(corner.y))
            return {};
    using rstd::cmp::max;
    using rstd::cmp::min;
    auto left = min(min(origin.x, end_x.x), min(end_y.x, opposite.x));
    auto top = min(min(origin.y, end_x.y), min(end_y.y, opposite.y));
    auto right = max(max(origin.x, end_x.x), max(end_y.x, opposite.x));
    auto bottom = max(max(origin.y, end_x.y), max(end_y.y, opposite.y));
    return { left, top, right - left, bottom - top };
}

auto intersect(Rect a, Rect b) -> Rect {
    auto left = rstd::cmp::max(a.x, b.x), top = rstd::cmp::max(a.y, b.y);
    auto right = rstd::cmp::min(a.x + a.width, b.x + b.width);
    auto bottom = rstd::cmp::min(a.y + a.height, b.y + b.height);
    return { left, top, right - left, bottom - top };
}

auto has_area(Rect rect) -> bool { return rect.valid() && rect.width > 0 && rect.height > 0; }

auto unite(Rect a, Rect b) -> Rect {
    if (!has_area(a))
        return b;
    auto left = rstd::cmp::min(a.x, b.x), top = rstd::cmp::min(a.y, b.y);
    auto right = rstd::cmp::max(a.x + a.width, b.x + b.width);
    auto bottom = rstd::cmp::max(a.y + a.height, b.y + b.height);
    return { left, top, right - left, bottom - top };
}

auto axis_aligned(Transform transform) -> bool {
    return (transform.b == 0 && transform.c == 0) || (transform.a == 0 && transform.d == 0);
}

struct ClipChain {
    Rect bounds;
    Transform transform;
    const ClipChain *previous;
};

auto project(Rect bounds, Transform transform, Rect clip, const ClipChain *chain) -> Rect {
    auto visible = intersect(clip, map_bounds(bounds, transform));
    if (!has_area(visible) || (axis_aligned(transform) && !chain))
        return visible;
    DocumentRevealRegion region(bounds);
    if (region.map(transform).is_err() || region.clip(clip).is_err())
        return {};
    for (; chain; chain = chain->previous) {
        auto inverse = chain->transform.inverse();
        if (inverse.is_none() || region.map(*inverse).is_err() || region.clip(chain->bounds).is_err() ||
            region.map(chain->transform).is_err())
            return {};
        if (region.points.is_empty())
            return {};
    }
    auto result = region.bounds();
    return result.is_ok() ? result.unwrap() : Rect {};
}

void append_label(String &label, ref<str> text) {
    if (text.is_empty())
        return;
    if (!label.is_empty())
        label.push_str(" "_str);
    label.push_str(text);
}
} // namespace

auto SemanticsPatch::clone() const -> SemanticsPatch {
    return {
        role,
        label ? Some(label->clone()) : None<String>(),
        value ? Some(value->clone()) : None<String>(),
        actions,
        merge_descendants,
        checked,
        collection,
        exclude_subtree,
        progress,
        indeterminate,
        selected,
        collection_position,
        password,
        expanded,
        live_region,
        long_press_label ? Some(long_press_label->clone()) : None<String>(),
    };
}

auto operator==(const SemanticsPatch &a, const SemanticsPatch &b) -> bool {
    return a.role == b.role && same_text(a.label, b.label) && same_text(a.value, b.value) &&
           a.actions == b.actions && a.merge_descendants == b.merge_descendants && a.checked == b.checked &&
           a.collection == b.collection && a.exclude_subtree == b.exclude_subtree && a.progress == b.progress &&
           a.indeterminate == b.indeterminate && a.selected == b.selected &&
           a.collection_position == b.collection_position && a.password == b.password && a.expanded == b.expanded &&
           a.live_region == b.live_region && same_text(a.long_press_label, b.long_press_label);
}

auto SemanticsSnapshot::get(SemanticsId id) const -> const SemanticsNode * {
    for (const auto &node : nodes())
        if (node.id == id)
            return &node;
    return nullptr;
}

auto Semantics::set(UiId id, SemanticsProperties properties) -> Result<empty, UiError> {
    return set_impl(id, rstd::move(properties), false);
}

auto Semantics::set_default(UiId id, SemanticsProperties properties) -> Result<empty, UiError> {
    return set_impl(id, rstd::move(properties), true);
}

auto Semantics::set_impl(UiId id, SemanticsProperties properties, bool defaults) -> Result<empty, UiError> {
    if (document_.routing() || !document_.can_animate())
        return Err(UiError::Routing);
    if (!valid_description(properties.role, properties.live_region, properties.actions, properties.progress))
        return Err(UiError::InvalidValue);
    if (auto stored = document_.state<StoredSemantics>(id, semantics_key())) {
        auto &slot = defaults ? stored->defaults : stored->custom;
        if (slot.is_some() && equal_properties(*slot, properties))
            return Ok(empty {});
        slot = Some(rstd::move(properties));
    } else {
        StoredSemantics state;
        (defaults ? state.defaults : state.custom) = Some(rstd::move(properties));
        auto attached = document_.attach_state(id, rstd::move(state), semantics_key());
        if (attached.is_err())
            return Err(attached.unwrap_err());
    }
    document_.bindings().wake();
    return Ok(empty {});
}

auto Semantics::clear(UiId id) -> Result<empty, UiError> {
    if (document_.routing() || !document_.can_animate())
        return Err(UiError::Routing);
    if (!document_.valid(id))
        return Err(UiError::InvalidId);
    if (auto stored = document_.state<StoredSemantics>(id, semantics_key()); stored && stored->custom.is_some()) {
        stored->custom = None();
        document_.bindings().wake();
    }
    return Ok(empty {});
}

auto Semantics::set_long_press(UiId id, BindingGuard action, bool enabled) -> Result<empty, UiError> {
    if (document_.routing() || !document_.can_animate())
        return Err(UiError::Routing);
    if (auto stored = document_.state<StoredSemantics>(id, semantics_key())) {
        if (stored->long_press.same_binding(action) && stored->long_press_enabled == enabled)
            return Ok(empty {});
        stored->long_press = rstd::move(action);
        stored->long_press_enabled = enabled;
    } else {
        auto attached = document_.attach_state(id, StoredSemantics { .long_press = rstd::move(action), .long_press_enabled = enabled }, semantics_key());
        if (attached.is_err())
            return attached;
    }
    document_.bindings().wake();
    return Ok(empty {});
}

auto Semantics::set_modifier(UiId id, NodeStateKey role, SemanticsPatch patch, SemanticsMerge merge)
    -> Result<empty, UiError> {
    if (document_.routing() || !document_.can_animate())
        return Err(UiError::Routing);
    if (!valid_description(patch.role ? *patch.role : SemanticsRole::Generic,
                           patch.live_region ? *patch.live_region : SemanticsLiveRegion::None,
                           patch.actions,
                           patch.progress))
        return Err(UiError::InvalidValue);
    if (auto stored = document_.state<StoredSemantics>(id, semantics_key())) {
        for (auto &modifier : stored->modifiers) {
            if (modifier.role != role)
                continue;
            if (modifier.patch != patch || modifier.merge != merge) {
                modifier.patch = rstd::move(patch);
                modifier.merge = merge;
                document_.bindings().wake();
            }
            return Ok(empty {});
        }
        stored->modifiers.push({ role, rstd::move(patch), merge });
    } else {
        StoredSemantics state;
        state.modifiers.push({ role, rstd::move(patch), merge });
        auto attached = document_.attach_state(id, rstd::move(state), semantics_key());
        if (attached.is_err())
            return attached;
    }
    document_.bindings().wake();
    return Ok(empty {});
}

auto Semantics::clear_modifier(UiId id, NodeStateKey role) -> Result<empty, UiError> {
    if (document_.routing() || !document_.can_animate())
        return Err(UiError::Routing);
    if (!document_.valid(id))
        return Err(UiError::InvalidId);
    if (auto stored = document_.state<StoredSemantics>(id, semantics_key())) {
        const auto len = stored->modifiers.len();
        stored->modifiers.retain([&](const auto &modifier) {
            return modifier.role != role;
        });
        if (stored->modifiers.len() != len) {
            stored->modifier_order.retain([&](auto current) {
                return current != role;
            });
            document_.bindings().wake();
        }
    }
    return Ok(empty {});
}

auto Semantics::has_modifier_contributions(UiId id) const -> bool {
    auto stored = document_.state<StoredSemantics>(id, semantics_key());
    return stored && !stored->modifiers.is_empty();
}

void Semantics::set_modifier_order(UiId id, slice<NodeStateKey> roles) {
    auto stored = document_.state<StoredSemantics>(id, semantics_key());
    if (!stored || stored->modifiers.is_empty())
        return;
    detail::DocumentVector<NodeStateKey> order { detail::document_allocator() };
    for (auto role : roles) {
        for (const auto &modifier : stored->modifiers)
            if (modifier.role == role) {
                order.push(NodeStateKey(role));
                break;
            }
    }
    if (order.as_slice() != stored->modifier_order.as_slice()) {
        stored->modifier_order = rstd::move(order);
        document_.bindings().wake();
    }
}

auto Semantics::snapshot() const -> SemanticsSnapshot {
    return snapshot_impl(false, nullptr);
}

auto Semantics::inspection_snapshot(Vec<SemanticsOmission> *omissions) const -> SemanticsSnapshot {
    if (omissions)
        omissions->clear();
    return snapshot_impl(true, omissions);
}

auto Semantics::snapshot_impl(bool inspect, Vec<SemanticsOmission> *omissions) const -> SemanticsSnapshot {
    Vec<SemanticsNode> nodes;
    auto snapshot = input_.snapshot();
    if (snapshot.is_none() || snapshot->root().is_none())
        return SemanticsSnapshot(rstd::move(nodes));
    auto focused = input_.focused();
    struct Merge {
        usize owner;
        bool collect_label;
    };
    auto describe = [&](UiId id) {
        auto stored = document_.state<StoredSemantics>(id, semantics_key());
        return stored ? stored->resolve() : None<ResolvedSemantics>();
    };
    // A pruned semantic branch can still have inspectable layout descendants.
    auto inspect_hidden = [&](auto &self, const UiVisual &parent) -> void {
        for (auto child : parent.children) {
            auto description = describe(child);
            if (description && description->properties.password)
                omissions->push({ child, SemanticsOmissionReason::Sensitive });
            else if (auto node = snapshot->get(child))
                self(self, *node);
        }
    };
    auto visit = [&](auto &self, UiId id, Transform transform, Rect clip, const ClipChain *chain, bool enabled, Option<SemanticsId> parent, Option<Merge> merge) -> void {
        auto visual = snapshot->get(id);
        if (!visual || !document_.valid(id))
            return;
        auto prune = [&]() {
            if (omissions)
                inspect_hidden(inspect_hidden, *visual);
        };
        auto description = inspect ? describe(id) : None<ResolvedSemantics>();
        auto omit = [&](SemanticsOmissionReason reason) {
            if (omissions && description)
                omissions->push({ id, reason });
        };
        if (description && description->properties.password) {
            omit(SemanticsOmissionReason::Sensitive);
            return;
        }
        const auto &properties = visual->properties;
        if (!properties.visible || properties.opacity == 0) {
            omit(SemanticsOmissionReason::Invisible);
            return prune();
        }
        transform = transform * properties.transform;
        if (transform.inverse().is_none())
            return prune();
        ClipChain own_clips[2];
        auto restrict_clip = [&](const Clip &local_clip, Transform local_transform, ClipChain &entry) {
            if (!local_clip.enabled)
                return;
            auto world = transform * local_transform;
            auto bounds = local_clip.bounds();
            clip = intersect(clip, map_bounds(bounds, world));
            if (!axis_aligned(world)) {
                entry = { bounds, world, chain };
                chain = &entry;
            }
        };
        restrict_clip(properties.clip, properties.clip_transform, own_clips[0]);
        restrict_clip(properties.layout_clip, properties.layout_clip_transform, own_clips[1]);
        if (!has_area(clip)) {
            omit(SemanticsOmissionReason::Clipped);
            return prune();
        }

        enabled = enabled && visual->enabled;
        if (!inspect)
            description = describe(id);
        const auto clear_descendants = description && description->clear_descendants;
        const auto password = description && description->properties.password;
        if (description && description->properties.exclude_subtree) {
            omit(SemanticsOmissionReason::ExcludeSubtree);
            return prune();
        }
        const bool in_scope = input_.allows_semantics(*snapshot, id);
        if (!in_scope)
            omit(SemanticsOmissionReason::OutOfScope);
        if (description && description->described && in_scope) {
            const auto *target = input_.modifier_focus_target(*visual);
            const bool local_visible = target ? visual->modifier_hit->find(target->role)->visible : visual->layer_content_visible;
            const auto local = local_visible ? input_.modifier_focus_bounds(*snapshot, id).unwrap_or(visual->layout_bounds)
                                             : Rect {};
            auto bounds = project(local, transform, clip, chain);
            auto mount = document_.mount_state(id);
            if (has_area(bounds) && mount.is_ok() && mount.unwrap().mounted &&
                mount.unwrap().generation == visual->mount_generation) {
                auto &value = description->properties;
                auto independent = value.actions || value.role == SemanticsRole::Dialog ||
                                   value.role == SemanticsRole::ProgressBar || value.role == SemanticsRole::Tab ||
                                   value.role == SemanticsRole::TabList || value.role == SemanticsRole::Link ||
                                   value.role == SemanticsRole::ComboBox || value.role == SemanticsRole::Menu ||
                                   value.role == SemanticsRole::MenuItem || value.role == SemanticsRole::Toolbar ||
                                   value.live_region != SemanticsLiveRegion::None || value.merge_descendants;
                if (merge.is_some() && !independent) {
                    omit(SemanticsOmissionReason::Merged);
                    if (merge->collect_label)
                        append_label(nodes[merge->owner].properties.label, value.label.as_str());
                } else {
                    if (!enabled)
                        value.actions = 0;
                    else if (!input_.focus_eligible(*snapshot, id))
                        value.actions &= ~focus_action;
                    if (!(value.actions & long_press_action))
                        value.long_press_label = {};
                    SemanticsId identity { id, visual->mount_generation };
                    merge = value.merge_descendants ? Some(Merge { nodes.len(), value.label.is_empty() }) : None<Merge>();
                    nodes.push({ identity, parent, bounds, rstd::move(value), enabled, focused == Some(id) && !input_.focused_text_link(id) });
                    parent = Some(identity);
                }
            } else if (!has_area(bounds))
                omit(local_visible ? SemanticsOmissionReason::Clipped : SemanticsOmissionReason::Invisible);
        }
        if (clear_descendants) {
            omit(SemanticsOmissionReason::ClearDescendants);
            return prune();
        }
        if (in_scope && visual->layer_content_visible && input_.text_link_view(*snapshot, id) &&
            document_.frame_current(snapshot->revision()) && !password) {
            const auto layout_clip = intersect(clip, map_bounds(visual->layout_bounds, transform));
            const ClipChain local_clip { visual->layout_bounds, transform, chain };
            const auto text_space = transform * visual->text_links_to_node();
            const auto focused_link = input_.focused_text_link(id);
            auto actions = enabled ? semantics_action_mask(SemanticsAction::Activate) : 0u;
            if (enabled && input_.focus_eligible(*snapshot, id))
                actions |= semantics_action_mask(SemanticsAction::Focus);
            if (has_area(layout_clip) && text_space.is_invertible())
                for (const auto &link : visual->text_links.links()) {
                    Rect bounds;
                    for (const auto &box : link.boxes) {
                        const auto visible = project({ box.bounds.x, box.bounds.y, box.bounds.width, box.bounds.height },
                                                     text_space,
                                                     layout_clip,
                                                     axis_aligned(transform) ? chain : &local_clip);
                        if (has_area(visible))
                            bounds = unite(bounds, visible);
                    }
                    if (!has_area(bounds))
                        continue;
                    SemanticsId identity { id, visual->mount_generation, visual->text_links_revision, Some(Serial(link.id)) };
                    SemanticsProperties link_properties {
                        .role = SemanticsRole::Link,
                        .label = link.label.clone(),
                        .actions = actions,
                    };
                    nodes.push({ identity, parent, bounds, rstd::move(link_properties), enabled, focused_link == Some(Serial(link.id)) });
                }
        }
        if (visual->children.is_empty() || !visual->layer_content_visible)
            return prune();
        Vec<ClipChain> modifier_clips;
        if (visual->modifier_hit) {
            const auto &clips = visual->modifier_hit->clips;
            modifier_clips.reserve(clips.len());
            for (const auto &entry : clips) {
                const auto local = entry.node_to_local.inverse();
                if (!local)
                    return prune();
                modifier_clips.push(ClipChain {});
                restrict_clip(entry.clip, *local, modifier_clips[modifier_clips.len() - usize(1)]);
            }
        }
        const auto child_space = transform * visual->child_space_transform();
        for (auto child : visual->children)
            self(self, child, child_space, clip, chain, enabled, parent, merge);
    };
    if (auto root = snapshot->get(*snapshot->root())) {
        auto surface = root->layout_slot.is_some() ? *root->layout_slot : root->layout_bounds;
        visit(visit, root->id, {}, surface, nullptr, true, None(), None());
    }
    return SemanticsSnapshot(rstd::move(nodes));
}

auto Semantics::perform(SemanticsId id, SemanticsAction action, Option<SemanticsPosition> position)
    -> Result<bool, InputError> {
    return perform_impl(id, action, position, {});
}

auto Semantics::perform_impl(SemanticsId id, SemanticsAction action, Option<SemanticsPosition> position,
                             Option<mut_ref<ActionGuard>> guard) -> Result<bool, InputError> {
    auto mask = semantics_action_mask(action);
    if (!mask || position.is_some() != (action == SemanticsAction::ScrollToPosition))
        return Err(InputError::InvalidEvent);
    auto mount = document_.mount_state(id.node);
    if (mount.is_err() || !mount.unwrap().mounted || mount.unwrap().generation != id.mount_generation)
        return Ok(false);
    if (id.text_link) {
        const auto revision = document_.text_links_revision(id.node);
        if ((action != SemanticsAction::Activate && action != SemanticsAction::Focus) ||
            revision.is_err() || *revision != id.text_links_revision)
            return Ok(false);
    }
    for (auto current = Some(id.node); current.is_some();) {
        auto style = document_.resolved_style(*current);
        auto relation = document_.parent_relation(*current);
        if (style.is_err() || relation.is_err() || !style->visible || style->opacity == 0 || !style->enabled)
            return Ok(false);
        auto parent = relation.unwrap();
        current = parent.is_some() ? Some(parent->parent) : None<UiId>();
    }
    auto state = guard ? inspection_snapshot() : snapshot();
    auto node = state.get(id);
    if (!node || !(node->properties.actions & mask) || (guard && !(**guard)(state, *node)))
        return Ok(false);
    return input_.dispatch_semantics(id.node, action, position, id.text_link);
}
} // namespace vui
