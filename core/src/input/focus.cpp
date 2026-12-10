module vui;
import :input.router;
import :document.reveal;

using namespace rstd::prelude;

namespace vui {
namespace {
using DestinationKind = FocusDestination::Kind;

auto move_destination(const FocusProperties &properties, FocusDirection direction) -> FocusDestination {
    switch (direction) {
    case FocusDirection::Next:
        return properties.next;
    case FocusDirection::Previous:
        return properties.previous;
    case FocusDirection::Up:
        return properties.up;
    case FocusDirection::Down:
        return properties.down;
    case FocusDirection::Enter:
        return properties.enter;
    case FocusDirection::Exit:
        return properties.exit;
    case FocusDirection::Left:
    case FocusDirection::Right: {
        const bool left = direction == FocusDirection::Left;
        const auto logical = left != properties.right_to_left ? properties.start : properties.end;
        return logical.kind == DestinationKind::Default ? (left ? properties.left : properties.right) : logical;
    }
    }
    return {};
}
}

auto EventRouter::focus_policy_index(UiId id) const -> usize {
    usize first {}, last = focus_policies_.len();
    while (first < last) {
        const auto middle = first + (last - first) / usize(2);
        if (focus_policies_[middle].node.slot < id.slot)
            first = middle + usize(1);
        else
            last = middle;
    }
    return first;
}

auto EventRouter::focus_policy(UiId id) const -> const FocusPolicy * {
    const auto index = focus_policy_index(id);
    return index < focus_policies_.len() && focus_policies_[index].node == id ? &focus_policies_[index] : nullptr;
}

auto EventRouter::modifier_focus_target(const UiVisual &visual) const -> const ModifierFocusTarget * {
    if (!visual.modifier_hit)
        return nullptr;
    auto targets = modifier_focus_targets_.get(visual.id.slot);
    if (!targets || (*targets)->node != visual.id)
        return nullptr;
    for (const auto &position : visual.modifier_hit->regions)
        for (const auto &target : (*targets)->targets)
            if (target.role == position.role)
                return &target;
    return nullptr;
}

auto EventRouter::modifier_focus_bounds(const InputSnapshot &snapshot, UiId id) const -> Option<Rect> {
    const auto *visual = snapshot.get(id);
    const auto *target = visual ? modifier_focus_target(*visual) : nullptr;
    if (!target)
        return None();
    const auto &geometry = *visual->modifier_hit.get();
    const auto &position = *geometry.find(target->role);
    const auto transform = position.node_to_local.inverse();
    DocumentRevealRegion region({ 0, 0, position.size.width, position.size.height });
    if (!transform || region.map(*transform).is_err())
        return Some(Rect {});
    for (usize i {}; i < position.enclosing_clips; ++i) {
        const auto &clip = geometry.clips[i];
        const auto inverse = clip.node_to_local.inverse();
        if (!inverse || region.map(clip.node_to_local).is_err())
            return Some(Rect {});
        if (region.clip(clip.clip.bounds()).is_err() || region.points.is_empty() || region.map(*inverse).is_err())
            return Some(Rect {});
    }
    return Some(region.bounds().unwrap_or(Rect {}));
}

auto EventRouter::focus_area(UiId id) const -> Option<Rect> {
    const auto policy = focus_policy(id);
    if (policy && policy->properties.focus_rect)
        return policy->properties.focus_rect;
    if (focus_ == Some(id))
        if (auto link = focused_text_link_bounds())
            return link;
    return update_ ? modifier_focus_bounds(*update_, id) : None<Rect>();
}

auto EventRouter::focus_retention_boundary(const InputSnapshot &snapshot, UiId target) const -> UiId {
    auto current = target;
    for (;;) {
        if (const auto policy = focus_policy(current); policy && policy->properties.retain_on_pointer_press_inside)
            return current;
        const auto *node = snapshot.get(current);
        if (!node || !node->parent)
            break;
        current = *node->parent;
    }
    return target;
}

auto EventRouter::set_focus_properties(UiId id, FocusProperties properties, Option<Box<FocusRoute>> route)
    -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || resolving_focus_ || document_.routing())
        return Err(InputError::Reentrant);
    if (!document_.valid(id))
        return Err(InputError::InvalidId);
    if (unsigned(properties.focusability) > unsigned(Focusability::Never) ||
        (properties.focus_rect && !properties.focus_rect->valid()))
        return Err(InputError::InvalidEvent);
    for (const auto &destination : { properties.next, properties.previous, properties.left, properties.right, properties.up, properties.down, properties.start, properties.end, properties.enter, properties.exit, properties.fallback }) {
        if (unsigned(destination.kind) > unsigned(DestinationKind::Target))
            return Err(InputError::InvalidEvent);
        if (destination.kind == DestinationKind::Target &&
            (!destination.target.valid() || destination.target.session != id.session))
            return Err(InputError::InvalidId);
    }
    const auto index = focus_policy_index(id);
    if (index < focus_policies_.len() && focus_policies_[index].node.slot == id.slot) {
        auto &policy = focus_policies_[index];
        if (policy.node != id || !properties.restore)
            policy.history = None();
        if (policy.node == id && policy.properties == properties && !policy.route && !route)
            return Ok(empty {});
        policy.node = id;
        policy.properties = properties;
        policy.route = rstd::move(route);
    } else {
        focus_policies_.insert(index, FocusPolicy { id, properties, rstd::move(route), {} });
    }
    document_.bindings().wake();
    return Ok(empty {});
}

auto EventRouter::clear_focus_properties(UiId id) -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || resolving_focus_ || document_.routing())
        return Err(InputError::Reentrant);
    const auto index = focus_policy_index(id);
    if (index < focus_policies_.len() && focus_policies_[index].node == id) {
        focus_policies_.remove(index);
        document_.bindings().wake();
    }
    return Ok(empty {});
}

auto EventRouter::set_modifier_focus_target(UiId id, NodeStateKey role, Focusability mode)
    -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || resolving_focus_ || document_.routing())
        return Err(InputError::Reentrant);
    if (!document_.valid(id))
        return Err(InputError::InvalidId);
    if (unsigned(mode) > unsigned(Focusability::Never))
        return Err(InputError::InvalidEvent);
    if (auto stored = modifier_focus_targets_.get_mut(id.slot); stored && (*stored)->node == id) {
        for (auto &entry : (*stored)->targets) {
            if (entry.role != role)
                continue;
            if (entry.mode != mode) {
                entry.mode = mode;
                document_.bindings().wake();
            }
            return Ok(empty {});
        }
        (*stored)->targets.push({ role, mode });
    } else {
        Vec<ModifierFocusTarget> targets;
        targets.push({ role, mode });
        (void)modifier_focus_targets_.insert(id.slot, ModifierFocusTargets { id, rstd::move(targets) });
    }
    document_.bindings().wake();
    return Ok(empty {});
}

void EventRouter::clear_modifier_focus_target(UiId id, NodeStateKey role) {
    auto stored = modifier_focus_targets_.get_mut(id.slot);
    if (!stored || (*stored)->node != id)
        return;
    auto &targets = (*stored)->targets;
    const auto count = targets.len();
    targets.retain([role](const auto &entry) {
        return entry.role != role;
    });
    const bool changed = targets.len() != count;
    if (targets.is_empty())
        (void)modifier_focus_targets_.remove(id.slot);
    if (changed)
        document_.bindings().wake();
}

auto EventRouter::focus_eligible(const InputSnapshot &snapshot, UiId id) const -> bool {
    const auto policy = focus_policy(id);
    auto capability = policy ? policy->properties.focusability : Focusability::Inherit;
    if (capability == Focusability::Inherit)
        if (auto visual = snapshot.get(id))
            if (auto target = modifier_focus_target(*visual))
                capability = target->mode;
    if (capability == Focusability::Never || (capability == Focusability::SystemDefined && input_mode_ == InputMode::Touch))
        return false;
    const bool require_focus = capability == Focusability::Inherit && !text_link_view(snapshot, id);
    return eligible(snapshot, id, false, require_focus);
}

auto EventRouter::bind_text_link_action(UiId node, TextLinkActivation action) -> Result<Binding, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || document_.routing())
        return Err(InputError::Reentrant);
    if (!document_.valid(node))
        return Err(InputError::InvalidId);
    if (auto current = text_link_actions_.get(node.slot);
        current && (*current)->node == node && (*current)->guard.alive())
        return Err(InputError::InvalidSequence);
    auto binding = document_.bindings().make();
    (void)text_link_actions_.insert(node.slot, TextLinkBinding { node, binding.guard(), rstd::move(action) });
    document_.bindings().wake();
    return Ok(rstd::move(binding));
}

auto EventRouter::text_link_view(const InputSnapshot &snapshot, UiId id) const -> const UiVisual * {
    const auto *view = snapshot.get(id);
    if (!view || view->text_links.links().is_empty())
        return nullptr;
    const auto action = text_link_actions_.get(id.slot);
    if (!action || (*action)->node != id || !(*action)->guard.alive())
        return nullptr;
    const auto revision = document_.text_links_revision(id);
    return revision.is_ok() && *revision == view->text_links_revision &&
                   input_current_mount(document_, snapshot, id)
               ? view
               : nullptr;
}

auto EventRouter::text_link_target(UiId node, Option<Serial> link) const -> Option<TextLinkFocus> {
    if (update_)
        if (const auto *view = text_link_view(*update_, node))
            for (const auto &span : view->text_links.links())
                if (!link || span.id == *link)
                    return Some(TextLinkFocus { span.id, view->text_links_revision, view->mount_generation });
    return None();
}

auto EventRouter::tab_text_link(UiId node, bool backwards, Option<Serial> after) const -> Option<Serial> {
    const auto *view = update_ ? text_link_view(*update_, node) : nullptr;
    if (!view)
        return None();
    const auto links = view->text_links.links();
    for (usize offset {}; offset < links.len(); ++offset) {
        const auto id = links[backwards ? links.len() - offset - usize(1) : offset].id;
        if (!after)
            return Some(Serial(id));
        if (id == *after)
            after = None();
    }
    return None();
}

auto EventRouter::focused_text_link(UiId node) const -> Option<Serial> {
    if (focus_ == Some(node) && text_link_focus_ &&
        text_link_target(node, Some(Serial(text_link_focus_->id))) == text_link_focus_)
        return Some(Serial(text_link_focus_->id));
    return None();
}

auto EventRouter::focused_text_link_bounds() const -> Option<Rect> {
    auto focused = focus_ ? focused_text_link(*focus_) : None<Serial>();
    if (!focused)
        return None();
    const auto *view = update_->get(*focus_);
    for (const auto &link : view->text_links.links()) {
        if (link.id != *focused || link.boxes.is_empty())
            continue;
        const auto first = link.boxes[usize()].bounds;
        Scalar left = first.x, right = first.x + first.width;
        Scalar top = first.y, bottom = first.y + first.height;
        for (const auto &box : link.boxes) {
            left = rstd::cmp::min(left, box.bounds.x);
            top = rstd::cmp::min(top, box.bounds.y);
            right = rstd::cmp::max(right, box.bounds.x + box.bounds.width);
            bottom = rstd::cmp::max(bottom, box.bounds.y + box.bounds.height);
        }
        DocumentRevealRegion region({ left, top, right - left, bottom - top });
        if (region.map(view->text_links_to_node()).is_ok())
            if (auto bounds = region.bounds(); bounds.is_ok())
                return Some(bounds.unwrap());
    }
    return None();
}

auto EventRouter::activate_text_link(UiId node, Serial link) -> bool {
    if (!window_focused_ || !text_link_target(node, Some(Serial(link))) ||
        !input_eligible(*update_, node, false, false))
        return false;
    auto action = text_link_actions_.get_mut(node.slot);
    return (*action)->activate->operator()(link);
}

auto EventRouter::focus_request_eligible(const InputSnapshot &snapshot, UiId id) const -> bool {
    const auto policy = focus_policy(id);
    return focus_eligible(snapshot, id) ||
           (policy && (policy->properties.group || policy->properties.restore) && eligible(snapshot, id, false, false));
}

auto EventRouter::focus_branch(UiId id) const -> bool {
    const auto policy = focus_policy(id);
    return focus_eligible(*update_, id) || (policy && (policy->properties.group || policy->properties.restore) &&
                                            eligible(*update_, id, false, false));
}

auto EventRouter::focus_override(const FocusPolicy &policy, FocusRouteRequest request) -> FocusDestination {
    if (policy.route) {
        const auto guarded = document_.routing() ? None<UiDocument::RouteScope>()
                                                 : Some(document_.acquire_route().unwrap());
        resolving_focus_ = true;
        const auto routed = (*policy.route)->operator()(request);
        resolving_focus_ = false;
        if (routed.kind != DestinationKind::Default)
            return routed;
    }
    switch (request.phase) {
    case FocusRoutePhase::Move:
        return move_destination(policy.properties, request.direction);
    case FocusRoutePhase::Enter:
        return policy.properties.enter;
    case FocusRoutePhase::Exit:
        return policy.properties.exit;
    case FocusRoutePhase::Restore:
        return policy.properties.fallback;
    }
    return {};
}

auto EventRouter::focus_order(FocusDirection direction) -> FocusDestination {
    if (!focus_)
        return {};
    if (const auto policy = focus_policy(*focus_)) {
        const auto phase = direction == FocusDirection::Enter  ? FocusRoutePhase::Enter
                           : direction == FocusDirection::Exit ? FocusRoutePhase::Exit
                                                               : FocusRoutePhase::Move;
        return focus_override(*policy, { phase, direction, focus_, {} });
    }
    return {};
}

auto EventRouter::saved_focus_child(const FocusPolicy &group) const -> Option<UiId> {
    const auto &saved = group.history;
    const auto *group_node = update_->get(group.node);
    if (!saved || !group_node || group_node->mount_generation != saved->group_mount)
        return None();
    const auto *child = update_->get(saved->child);
    if (child && child->mount_generation == saved->child_mount &&
        input_descendant(*update_, group.node, saved->child) && focus_eligible(*update_, saved->child))
        return Some(UiId(saved->child));
    if (!saved->key)
        return None();
    Option<UiId> replacement;
    for (const auto &candidate : focus_policies_) {
        if (candidate.properties.restoration_key != saved->key || candidate.node == group.node ||
            !input_descendant(*update_, group.node, candidate.node) || !focus_eligible(*update_, candidate.node))
            continue;
        if (replacement)
            return None();
        replacement = Some(UiId(candidate.node));
    }
    return replacement;
}

auto EventRouter::resolve_focus_request(Option<UiId> target, FocusDirection direction) -> FocusDestination {
    if (target == focus_)
        return {};
    const auto in_group = [&](UiId group, Option<UiId> child) {
        return child && input_descendant(*update_, group, *child);
    };
    const auto goal = [&](UiId id) -> Option<UiId> {
        if (focus_eligible(*update_, id))
            return Some(UiId(id));
        if (focus_request_eligible(*update_, id))
            return focus_group_descendant(id, direction);
        return None();
    };
    auto next = target ? goal(*target) : None<UiId>();
    if (target && !next)
        return FocusDestination::cancel();
    const auto origin = focus_ ? path(*update_, *focus_) : Vec<UiId> {};
    Vec<UiId> exited, entered, proposals;
    const auto first_visit = [](Vec<UiId> &visited, UiId id) {
        for (const auto value : visited)
            if (value == id)
                return false;
        visited.push(UiId(id));
        return true;
    };
    if (next)
        proposals.push(UiId(*next));
    for (unsigned attempt {}; attempt < 256; ++attempt) {
        if (next == focus_)
            return next == target || !next ? FocusDestination {} : FocusDestination::to(*next);
        FocusDestination redirect;
        auto i = origin.len();
        if (i > usize())
            --i;
        while (i > usize()) {
            const auto group = origin[--i];
            if (in_group(group, next))
                break;
            if (const auto policy = focus_policy(group); policy && first_visit(exited, group)) {
                redirect = focus_override(*policy, { FocusRoutePhase::Exit, direction, focus_, next });
                if (redirect.kind != DestinationKind::Default)
                    break;
            }
        }
        if (redirect.kind == DestinationKind::Default && next) {
            const auto entering = path(*update_, *next);
            for (const auto group : entering) {
                if (group == *next || (focus_ != Some(UiId(group)) && in_group(group, focus_)))
                    continue;
                const auto policy = focus_policy(group);
                if (!policy || !first_visit(entered, group))
                    continue;
                redirect = focus_override(*policy, { FocusRoutePhase::Enter, direction, focus_, next });
                if (redirect.kind != DestinationKind::Default)
                    break;
                if (!policy->properties.restore)
                    continue;
                if (const auto saved = saved_focus_child(*policy)) {
                    redirect = FocusDestination::to(*saved);
                    break;
                }
                redirect = focus_override(*policy, { FocusRoutePhase::Restore, direction, focus_, next });
                if (redirect.kind == DestinationKind::Target && !goal(redirect.target))
                    redirect = {};
                if (redirect.kind != DestinationKind::Default)
                    break;
            }
        }
        if (redirect.kind == DestinationKind::Default)
            return next == target || !next ? FocusDestination {} : FocusDestination::to(*next);
        if (redirect.kind == DestinationKind::Cancel)
            return redirect;
        const auto resolved = goal(redirect.target);
        if (!resolved || (resolved != next && !first_visit(proposals, *resolved)))
            return FocusDestination::cancel();
        next = resolved;
    }
    return FocusDestination::cancel();
}

void EventRouter::remember_focus_exit(Option<UiId> from, Option<UiId> to) {
    if (!from || !update_ || focus_policies_.is_empty())
        return;
    const auto *child = update_->get(*from);
    if (!child)
        return;
    const auto child_policy = focus_policy(*from);
    const auto key = child_policy ? child_policy->properties.restoration_key : Serial {};
    auto ancestor = child->parent;
    while (ancestor) {
        const auto *group = update_->get(*ancestor);
        if (!group || (to && input_descendant(*update_, *ancestor, *to)))
            break;
        const auto index = focus_policy_index(*ancestor);
        if (index < focus_policies_.len()) {
            auto &policy = focus_policies_[index];
            if (policy.node == *ancestor && policy.properties.restore)
                policy.history = Some(FocusHistory { *from, group->mount_generation, child->mount_generation, key });
        }
        ancestor = group->parent;
    }
}
}
