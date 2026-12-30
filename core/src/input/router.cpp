module vui;
import :document.memory;
import :input.router;
import :interaction.navigation;
import :document.reveal;
using namespace rstd::prelude;

namespace vui {
struct EventRouter::NodeRoutes {
    detail::DocumentVector<usize> behaviors { detail::document_allocator() };
    detail::DocumentVector<usize> handlers { detail::document_allocator() };
};

namespace {
auto valid_scroll_amount(Point amount, Point remaining) -> bool {
    auto valid = [](Scalar value, Scalar available) {
        return finite(value) && (available >= 0 ? value >= 0 && value <= available : value <= 0 && value >= available);
    };
    return valid(amount.x, remaining.x) && valid(amount.y, remaining.y);
}

auto spatial(FocusDirection direction) -> bool {
    return direction >= FocusDirection::Left && direction <= FocusDirection::Down;
}

auto cursor_outside_layout_bounds(const InputSnapshot &snapshot, UiId target, Point position) -> bool {
    const auto *node = snapshot.get(target);
    if (!node)
        return false;
    DocumentRevealRegion region(node->layout_bounds);
    while (node) {
        const auto &props = node->properties;
        auto clip_bounds = [&](const Clip &clip, Transform transform) {
            if (!clip.enabled)
                return true;
            const auto inverse = transform.inverse();
            return inverse && region.map(*inverse).is_ok() && region.clip(clip.bounds()).is_ok() &&
                   region.map(transform).is_ok();
        };
        if (!clip_bounds(props.clip, props.clip_transform) ||
            !clip_bounds(props.layout_clip, props.layout_clip_transform) ||
            region.map(visual_to_parent(snapshot, *node)).is_err())
            return false;
        if (!node->parent) {
            const auto bounds = region.bounds();
            return bounds.is_ok() && !bounds->contains(position);
        }
        node = snapshot.get(*node->parent);
    }
    return false;
}

struct FocusBounds {
    Scalar near, far, cross_start, cross_end;
};

auto focus_bounds(const InputSnapshot &snapshot, UiId id, FocusDirection direction, Option<Rect> area) -> Option<FocusBounds> {
    const auto *visual = snapshot.get(id);
    auto transform = snapshot.local_to_surface(id);
    if (!visual || transform.is_err())
        return None();
    const auto rect = area ? *area : visual->layout_bounds;
    const Point corners[] = { transform->map({ rect.x, rect.y }), transform->map({ rect.x + rect.width, rect.y }), transform->map({ rect.x, rect.y + rect.height }), transform->map({ rect.x + rect.width, rect.y + rect.height }) };
    const bool horizontal = direction == FocusDirection::Left || direction == FocusDirection::Right;
    const bool reverse = direction == FocusDirection::Left || direction == FocusDirection::Up;
    const auto along = [&](Point value) {
        return (reverse ? -1 : 1) * (horizontal ? value.x : value.y);
    };
    const auto across = [&](Point value) {
        return horizontal ? value.y : value.x;
    };
    FocusBounds bounds { along(corners[0]), along(corners[0]), across(corners[0]), across(corners[0]) };
    for (const auto corner : corners) {
        if (!finite(corner.x) || !finite(corner.y))
            return None();
        const auto a = along(corner);
        const auto c = across(corner);
        bounds.near = rstd::cmp::min(bounds.near, a);
        bounds.far = rstd::cmp::max(bounds.far, a);
        bounds.cross_start = rstd::cmp::min(bounds.cross_start, c);
        bounds.cross_end = rstd::cmp::max(bounds.cross_end, c);
    }
    return Some(bounds);
}

auto directional_candidate(FocusBounds source, FocusBounds target) -> bool {
    return (source.near < target.near || source.far <= target.near) && source.far < target.far;
}

auto directional_score(FocusBounds source, FocusBounds target) -> Scalar {
    const auto along = rstd::cmp::max(Scalar(), target.near - source.far);
    const auto across = (target.cross_start - source.cross_start) * .5 + (target.cross_end - source.cross_end) * .5;
    return 13 * along * along + across * across;
}

auto beam_wins(FocusBounds source, FocusBounds target, FocusBounds other, bool horizontal) -> bool {
    const auto overlaps = [&](FocusBounds rect) {
        return source.cross_end > rect.cross_start && source.cross_start < rect.cross_end;
    };
    if (!overlaps(target) || overlaps(other))
        return false;
    if (other.near < source.far || horizontal)
        return true;
    return rstd::cmp::max(Scalar(), target.near - source.far) < rstd::cmp::max(Scalar(1), other.far - source.far);
}
}

auto EventContext::consume_scroll(Point amount) -> Result<empty, InputError> {
    if (event_.input.type != EventType::Wheel || !valid_scroll_amount(amount, remaining_scroll_))
        return Err(InputError::InvalidEvent);
    remaining_scroll_.x -= amount.x;
    remaining_scroll_.y -= amount.y;
    return Ok(empty {});
}

auto EventContext::can_defer_scroll() const -> bool {
    return scroll_behavior_ && !router_.wheel_completion_ && !default_prevented() && remaining_scroll_ != Point {};
}

auto EventContext::defer_scroll_completion(Box<ScrollCompletion> completion) -> Result<empty, InputError> {
    auto guard = *scroll_behavior_ ? Some(BindingGuard(**scroll_behavior_)) : None<BindingGuard>();
    router_.wheel_completion_ = Some(EventRouter::WheelCompletion { rstd::move(completion), rstd::move(guard) });
    return Ok(empty {});
}

void EventRouter::index_routes() {
    if (!routes_dirty_)
        return;
    auto probes = document_.active_work_probes_;
    auto work = UiWorkProbes::span(probes, UiWork::IndexRoutes);
    if (probes) {
        auto &counts = probes->counts(UiWork::IndexRoutes);
        counts.checked += (node_routes_.len() + behaviors_.len() + handlers_.len()).to_primitive();
        counts.changed += (behaviors_.len() + handlers_.len()).to_primitive();
    }
    for (auto &row : node_routes_) {
        row.behaviors.clear();
        row.handlers.clear();
    }
    every_sample_ = {};
    motion_handlers_ = {};
    positioned_behaviors_ = {};
    auto row = [&](UiId id) -> NodeRoutes & {
        while (node_routes_.len() <= usize(id.slot))
            node_routes_.push(NodeRoutes {});
        return node_routes_[usize(id.slot)];
    };
    for (usize i {}; i < behaviors_.len(); ++i) {
        const auto &entry = behaviors_[i];
        row(entry->target).behaviors.push(usize(i));
        if (!entry->binding || entry->binding->alive()) {
            if (entry->delivery == InputDelivery::EverySample)
                ++every_sample_;
            if (entry->input_position)
                ++positioned_behaviors_;
        }
    }
    for (usize i {}; i < handlers_.len(); ++i) {
        const auto &entry = handlers_[i];
        row(entry->target).handlers.push(usize(i));
        if (entry->active && (entry->binding.is_none() || entry->binding->alive()) &&
            (entry->type == EventType::PointerMove || entry->type == EventType::PointerEnter ||
             entry->type == EventType::PointerLeave))
            ++motion_handlers_;
    }
    routes_dirty_ = false;
}

void EventRouter::path(const InputSnapshot &update, UiId id, Vec<UiId> &result) {
    result.clear();
    auto cursor = Some(id);
    while (cursor) {
        auto node = update.get(*cursor);
        if (!node) {
            result.clear();
            return;
        }
        result.push(UiId(*cursor));
        cursor = node->parent;
    }
    if (result.is_empty() || update.root().is_none() ||
        result[result.len() - usize(1)] != *update.root()) {
        result.clear();
        return;
    }
    for (usize i {}; i < result.len() / usize(2); ++i)
        rstd::swap(result[i], result[result.len() - usize(1) - i]);
}

auto EventRouter::path(const InputSnapshot &update, UiId id) -> Vec<UiId> {
    Vec<UiId> result;
    path(update, id, result);
    return result;
}

auto EventRouter::local(const InputSnapshot &update, slice<UiId> route, usize index, Point point) -> Point {
    for (usize i {}; i <= index; ++i) {
        auto inverse = visual_to_parent(update, *update.get(route[i])).inverse();
        if (inverse.is_none())
            return {};
        point = inverse->map(point);
    }
    return point;
}

void EventRouter::refresh_contacts() {
    contacts_.clear();
    for (const auto &value : pointers_) {
        if (!value.buttons && !value.contact)
            continue;
        contacts_.push({ { value.device, value.id },
                         value.sequence,
                         value.position,
                         value.kind,
                         value.buttons != 0 || value.contact });
    }
}

auto EventRouter::pointer(Index id, DeviceId device) -> Pointer * {
    for (auto &value : pointers_)
        if (value.id == id && value.device == device)
            return &value;
    return nullptr;
}

void EventRouter::record_recipient(Pointer *pointer, const RoutedEvent &event, Serial registration, Serial group) {
    if (!pointer)
        return;
    if (event.input.type == EventType::PointerCancel) {
        pointer->recipients.retain([&](const PointerRecipient &recipient) {
            return recipient.registration != registration &&
                   (!group || recipient.group != group || recipient.current != event.current ||
                    recipient.phase != event.phase);
        });
        return;
    }
    if (!pointer->buttons && !pointer->contact)
        return;
    for (auto &recipient : pointer->recipients)
        if (recipient.registration == registration) {
            recipient.target = event.target;
            recipient.phase = event.phase;
            return;
        }
    pointer->recipients.push({ registration, group, event.current, event.target, event.phase });
}

void EventRouter::invoke_positioned(BehaviorEntry &entry, EventContext &context, const RoutedEvent &event,
                                    const ModifierHitRegion *region, bool inside) {
    auto positioned = event;
    if (region)
        positioned.local = region->node_to_local.map(event.local);
    EventContext scoped(*this, positioned, context.stopped_, context.prevented_, context.remaining_scroll_);
    scoped.registration_ = entry.registration;
    scoped.retiring_ = context.retiring_;
    scoped.scroll_behavior_ = context.scroll_behavior_;
    scoped.host_local_ = Some(Point(event.local));
    scoped.modifier_contains_ = inside;
    entry.invoke(scoped, positioned);
}

void EventRouter::behavior(const InputSnapshot &snapshot, EventContext &context, const RoutedEvent &event,
                           bool prevented, Pointer *pointer) {
    auto type = event.input.type;
    if (sharing_ && event.phase == RoutePhase::Bubble)
        for (auto target : shared_targets_)
            if (target == event.current)
                return;
    bool cleanup = type == EventType::PointerCancel || type == EventType::CaptureLost ||
                   type == EventType::TextInputCancelled || type == EventType::FocusLost ||
                   type == EventType::FocusGained || type == EventType::PointerUp || type == EventType::KeyUp ||
                   type == EventType::PointerEnter || type == EventType::PointerLeave;
    if (event.phase != RoutePhase::Capture && (!prevented || cleanup)) {
        auto row = node_routes(event.current);
        if (row) {
            const auto *visual = snapshot.get(event.current);
            const auto *geometry = visual ? visual->modifier_hit.get() : nullptr;
            auto positioned_pointer_event = type == EventType::PointerDown || type == EventType::PointerMove ||
                                            type == EventType::PointerUp || type == EventType::PointerCancel ||
                                            type == EventType::CaptureGained || type == EventType::CaptureLost ||
                                            type == EventType::Wheel;
            auto inside_position = [&](const BehaviorEntry &entry, const ModifierHitRegion *region) {
                return !entry.input_position || (region && geometry->contains(*region, event.local));
            };
            const BehaviorEntry *last = nullptr;
            if (type == EventType::Wheel && wheel_deferral_)
                for (auto index : row->behaviors) {
                    auto &item = behaviors_[index];
                    if (item->target == event.current && (item->binding.is_none() || item->binding->alive()) &&
                        inside_position(*item, item->input_position && geometry ? geometry->find(item->role) : nullptr))
                        last = item.get();
                }
            for (auto index : row->behaviors) {
                auto &item = behaviors_[index];
                ++work_.behaviors_examined;
                if (item->target == event.current && (item->binding.is_none() || item->binding->alive())) {
                    if (context.default_prevented() && !cleanup)
                        break;
                    const auto positioned = item->input_position && positioned_pointer_event;
                    const auto *region = positioned && geometry ? geometry->find(item->role) : nullptr;
                    const bool inside = !positioned || inside_position(*item, region);
                    auto tracked = pointer;
                    if (item->input_position) {
                        if (type == EventType::PointerEnter || type == EventType::PointerLeave)
                            continue; // Scoped hover is dispatched per registration.
                        if (positioned && !tracked && event.input.sequence) {
                            tracked = this->pointer(event.input.pointer, event.input.device);
                            if (tracked && tracked->sequence != event.input.sequence)
                                tracked = nullptr;
                        }
                        if (positioned) {
                            bool participating = tracked && tracked->capture_registration == item->registration;
                            if (tracked && !participating)
                                for (const auto &recipient : tracked->recipients)
                                    participating |= recipient.registration == item->registration;
                            if (type == EventType::PointerUp || type == EventType::PointerCancel ||
                                type == EventType::CaptureGained || type == EventType::CaptureLost ||
                                (type == EventType::PointerMove && tracked && (tracked->buttons || tracked->contact))) {
                                if (!participating)
                                    continue;
                            } else if (!inside)
                                continue;
                        }
                    }
                    if (item.get() == last)
                        context.scroll_behavior_ = &item->binding;
                    context.registration_ = item->registration;
                    if (positioned) {
                        if (type == EventType::PointerDown || type == EventType::PointerMove || type == EventType::PointerCancel)
                            record_recipient(tracked, event, item->registration, item->group);
                        invoke_positioned(*item, context, event, region, inside);
                    } else {
                        record_recipient(pointer, event, item->registration, item->group);
                        item->invoke(context, event);
                    }
                    context.scroll_behavior_ = nullptr;
                }
            }
        }
    }
}

void EventRouter::invoke(const InputSnapshot &update, slice<UiId> nodes, usize index, RoutePhase phase,
                         RouteState &route) {
    ++work_.routes;
    const auto &input = route.input;
    RoutedEvent event {
        input,
        route.target,
        nodes[index],
        phase,
        local(update, nodes, index, input.position),
        update.revision()
    };
    EventContext context(*this, event, route.stopped, route.prevented, route.remaining);
    bool cleanup = input.type == EventType::PointerCancel || input.type == EventType::CaptureLost ||
                   input.type == EventType::FocusLost || input.type == EventType::PointerLeave ||
                   input.type == EventType::TextInputCancelled;
    bool pointer_input = input.type != EventType::KeyDown && input.type != EventType::KeyUp &&
                         input.type != EventType::TextInput && input.type != EventType::TextEditing &&
                         input.type != EventType::TextTransaction && input.type != EventType::TextInputCancelled &&
                         input.type != EventType::ClipboardResult && input.type != EventType::ClipboardWriteResult &&
                         input.type != EventType::FocusGained && input.type != EventType::FocusLost;
    // The router has already validated these deliveries against the originating mount.
    const bool delivery = input.type == EventType::ControlAction || input.type == EventType::ClipboardResult ||
                          input.type == EventType::ClipboardWriteResult;
    bool allowed = cleanup || delivery || scopes_.allows(update, event.current, pointer_input);
    auto row = node_routes(event.current);
    if (row)
        for (auto index : row->handlers) {
            auto *handler = handlers_[index].get();
            ++work_.handlers_examined;
            if (handler->active && (handler->binding.is_none() || handler->binding->alive()) &&
                handler->id.value < route.cutoff && handler->target == event.current && handler->type == input.type &&
                handler->phase == phase && (allowed || handler->access == ScopeAccess::Global)) {
                context.registration_ = handler->registration;
                if (handler->group)
                    record_recipient(route.pointer, event, handler->registration, handler->group);
                handler->invoke(context, event);
            }
        }
    if (allowed)
        behavior(update, context, event, route.prevented, route.pointer);
}

void EventRouter::bubble(const InputSnapshot &update, Vec<UiId> &nodes, usize cursor, RouteState &route) {
    while (cursor > usize() && !route.stopped && !wheel_completion_)
        invoke(update, nodes.as_slice(), --cursor, RoutePhase::Bubble, route);
    if (wheel_completion_) {
        auto completion = wheel_completion_.unwrap();
        wheel_completion_ = None();
        deferred_wheel_ = Some(
            DeferredWheel { InputSnapshot(update), rstd::move(nodes), cursor, rstd::move(route), rstd::move(completion) });
    }
}

auto EventRouter::route(const InputSnapshot &update, UiId target, InputEvent input, bool direct) -> bool {
    path(update, target, route_nodes_);
    auto &nodes = route_nodes_;
    if (nodes.is_empty())
        return false;
    RouteState route { input, target, next_handler_, input.scroll_delta };
    if (input.sequence && (input.type == EventType::PointerDown || input.type == EventType::PointerMove ||
                           input.type == EventType::PointerCancel))
        if (auto state = pointer(input.pointer, input.device); state && state->sequence == input.sequence)
            route.pointer = state;
    auto last = nodes.len() - usize(1);
    if (!direct)
        for (usize i {}; i < last && !route.stopped; ++i)
            invoke(update, nodes.as_slice(), i, RoutePhase::Capture, route);
    if (!route.stopped)
        invoke(update, nodes.as_slice(), last, RoutePhase::Target, route);
    else if (input.type == EventType::KeyUp || input.type == EventType::PointerUp ||
             input.type == EventType::PointerCancel) {
        bool suppressed = true;
        RoutedEvent event { input,
                            target,
                            target,
                            RoutePhase::Target,
                            local(update, nodes.as_slice(), last, input.position),
                            update.revision() };
        EventContext context(*this, event, route.stopped, suppressed, route.remaining);
        behavior(update, context, event, true, route.pointer);
    }
    if (!direct)
        bubble(update, nodes, last, route);
    return route.prevented;
}

auto EventRouter::dispatch_for_session(InputEvent input) -> Result<empty, InputError> {
    wheel_deferral_ = input.type == EventType::Wheel;
    auto result = dispatch(rstd::move(input));
    wheel_deferral_ = false;
    return result;
}

auto EventRouter::resume_wheel() -> Result<empty, InputError> {
    auto deferred = deferred_wheel_.unwrap();
    deferred_wheel_ = None();
    const auto &owner = deferred.nodes[deferred.cursor];
    if (!update_ || !window_focused_ || !eligible(*update_, owner, true) ||
        (deferred.completion.guard && !deferred.completion.guard->alive()))
        return Ok(empty {});
    for (usize i {}; i <= deferred.cursor; ++i) {
        const auto id = deferred.nodes[i];
        const auto *before = deferred.snapshot.get(id);
        const auto *current = update_->get(id);
        if (!current || current->mount_generation != before->mount_generation || current->parent != before->parent)
            return Ok(empty {});
    }
    begin();
    auto &route = deferred.route;
    const auto consumed = deferred.completion.complete->operator()();
    if (valid_scroll_amount(consumed, route.remaining)) {
        route.remaining.x -= consumed.x;
        route.remaining.y -= consumed.y;
        route.prevented |= route.remaining == Point {};
        wheel_deferral_ = true;
        bubble(deferred.snapshot, deferred.nodes, deferred.cursor, route);
        wheel_deferral_ = false;
    } else {
        failure_ = Some(InputError::InvalidEvent);
    }
    return end();
}

auto EventRouter::event(EventType type, const Pointer &pointer) -> InputEvent {
    InputEvent result;
    result.type = type;
    result.pointer = pointer.id;
    result.position = pointer.position;
    result.pointer_kind = pointer.kind;
    result.device = pointer.device;
    result.sequence = pointer.sequence;
    result.sample_time = pointer.sample_time;
    return result;
}

void EventRouter::hover(Pointer &pointer, Option<UiId> target) {
    if (pointer.hover == target && !pointer.hover_dirty) {
        positioned_hover(pointer);
        return;
    }
    auto old = rstd::move(pointer.hover_path);
    if (old.is_empty() && pointer.hover.is_some())
        old = path(*update_, *pointer.hover);
    auto next = target.is_some() ? path(*update_, *target) : Vec<UiId> {};
    pointer.hover = target;
    pointer.hover_dirty = false;
    for (auto id : next)
        pointer.hover_path.push(UiId(id));
    auto contains = [](const Vec<UiId> &nodes, UiId id) {
        for (auto value : nodes)
            if (value == id)
                return true;
        return false;
    };
    for (auto i = old.len(); i > usize(); --i)
        if (!contains(next, old[i - usize(1)]))
            route(*update_, old[i - usize(1)], event(EventType::PointerLeave, pointer), true);
    for (auto id : next)
        if (!contains(old, id))
            route(*update_, id, event(EventType::PointerEnter, pointer), true);
    positioned_hover(pointer);
}

void EventRouter::prune_hover(Pointer &pointer, const InputSnapshot *next) {
    // A replaced hit target may still be inside the same hovered parent. Diff surviving
    // mounts against the next hit instead of sending a transient leave to the entire path.
    auto retained = [&](UiId id) {
        return next ? same_mount(*next, id, true) : input_current_mount(document_, *update_, id);
    };
    const auto count = pointer.hover_path.len();
    for (auto i = count; i > usize(); --i) {
        auto id = pointer.hover_path[i - usize(1)];
        if (retained(id))
            continue;
        if (pointer.hover == Some(id))
            pointer.hover = None();
        route(*update_, id, event(EventType::PointerLeave, pointer), true);
        pointer.hover_path.remove(i - usize(1));
    }
    if (pointer.hover_path.len() == count)
        return;
    pointer.hover_dirty = true;
    if (!pointer.positioned_hover.is_empty()) {
        Vec<PositionedHover> kept;
        for (const auto &entry : pointer.positioned_hover)
            if (retained(entry.node))
                kept.push(PositionedHover(entry));
        publish_positioned_hover(pointer, rstd::move(kept));
    }
}

void EventRouter::positioned_hover(Pointer &pointer) {
    index_routes();
    if (positioned_behaviors_ == usize() && pointer.positioned_hover.is_empty())
        return;
    Vec<PositionedHover> next;
    Transform to_surface;
    usize projected {};
    for (usize index {}; index < pointer.hover_path.len(); ++index) {
        const auto id = pointer.hover_path[index];
        const auto *node = update_->get(id);
        if (!node || !node->modifier_hit || node->modifier_hit->regions.is_empty())
            continue;
        const auto row = node_routes(id);
        if (!row || !scopes_.allows(*update_, id, true))
            continue;
        for (; projected <= index; ++projected)
            to_surface = to_surface * visual_to_parent(*update_, *update_->get(pointer.hover_path[projected]));
        const auto inverse = to_surface.inverse();
        if (!inverse)
            continue;
        const auto local_position = inverse->map(pointer.position);
        const auto &geometry = *node->modifier_hit.get();
        for (auto entry_index : row->behaviors) {
            const auto &entry = *behaviors_[entry_index];
            if (!entry.input_position || entry.target != id || (entry.binding && !entry.binding->alive()))
                continue;
            const auto *region = geometry.find(entry.role);
            if (region && geometry.contains(*region, local_position))
                next.push({ id, entry.registration });
        }
    }
    publish_positioned_hover(pointer, rstd::move(next));
}

void EventRouter::publish_positioned_hover(Pointer &pointer, Vec<PositionedHover> next) {
    auto contains = [](const Vec<PositionedHover> &set, const PositionedHover &candidate) {
        for (const auto &entry : set)
            if (entry == candidate)
                return true;
        return false;
    };
    auto notify = [&](const PositionedHover &hovered, bool entered) {
        const auto row = node_routes(hovered.node);
        const auto *node = update_->get(hovered.node);
        if (!row || !node)
            return;
        auto transform = update_->local_to_surface(hovered.node);
        auto inverse = transform ? transform->inverse() : None<Transform>();
        if (!inverse)
            return;
        for (auto index : row->behaviors) {
            auto &entry = *behaviors_[index].get();
            if (entry.registration != hovered.registration || (entry.binding && !entry.binding->alive()))
                continue;
            RoutedEvent hovered_event { event(entered ? EventType::PointerEnter : EventType::PointerLeave, pointer),
                                        hovered.node,
                                        hovered.node,
                                        RoutePhase::Target,
                                        inverse->map(pointer.position),
                                        update_->revision() };
            bool stopped {}, prevented {};
            Point remaining;
            EventContext context(*this, hovered_event, stopped, prevented, remaining);
            const auto region = node->modifier_hit ? node->modifier_hit->find(entry.role) : nullptr;
            invoke_positioned(entry, context, hovered_event, region, entered);
            return;
        }
    };
    auto old = rstd::exchange(pointer.positioned_hover, rstd::move(next));
    for (auto i = old.len(); i > usize(); --i)
        if (!contains(pointer.positioned_hover, old[i - usize(1)]))
            notify(old[i - usize(1)], false);
    for (const auto &entry : pointer.positioned_hover)
        if (!contains(old, entry))
            notify(entry, true);
}

void EventRouter::passive_hover(Pointer &pointer, Option<PassiveHoverTarget> target) {
    if (pointer.passive_hover == target)
        return;
    auto previous = pointer.passive_hover;
    pointer.passive_hover = target;
    auto notify = [&](PassiveHoverTarget region, bool entered) {
        for (const auto &other : pointers_)
            if (&other != &pointer && other.passive_hover == Some(region))
                return;
        for (auto &entry : passive_hover_observers_)
            if (entry.target == region && entry.guard.alive()) {
                (*entry.changed)(entered);
                return;
            }
    };
    if (previous)
        notify(*previous, false);
    if (target)
        notify(*target, true);
}

void EventRouter::clear_hover(Pointer &pointer) {
    hover(pointer, None());
    passive_hover(pointer, None());
}

void EventRouter::update_hover(Pointer &pointer) {
    if (!needs_hover(pointer))
        return;
    pointer.hit_pending = false;
    auto probes = document_.active_work_probes_;
    auto work = UiWorkProbes::span(probes, UiWork::HoverHit);
    Option<UiId> target;
    Option<PassiveHoverTarget> observed;
    if (pointer.kind == PointerKind::Mouse && !passive_hover_observers_.is_empty()) {
        const auto observe = [&](const UiVisual &node, Point local, bool on_hit_path) {
            if (observed)
                return;
            for (const auto &entry : passive_hover_observers_) {
                if (entry.target.node != node.id || !entry.guard.alive() || (entry.require_hit && !on_hit_path))
                    continue;
                const auto &modifier = entry.target.modifier;
                const auto *region = modifier && node.modifier_hit ? node.modifier_hit->find(*modifier) : nullptr;
                const bool inside = modifier ? region && node.modifier_hit->contains(*region, local)
                                             : node.layout_bounds.contains(local);
                if (inside && scopes_.allows(*update_, node.id, true)) {
                    observed = Some(PassiveHoverTarget(entry.target));
                    break;
                }
            }
        };
        target = HitTest::target_at_observing(*update_, pointer.position, [](UiId) {
            return true;
        },
                                              observe,
                                              [this](const UiVisual &node, Point local, bool ordinary) {
                                                  return hit_self(node, local, ordinary);
                                              });
        if (target && !scopes_.allows(*update_, *target, true))
            target = None();
    } else
        target = hit_at(*update_, pointer.position);
    if (probes) {
        auto &counts = probes->counts(UiWork::HoverHit);
        ++counts.checked;
        counts.changed += target != pointer.hover;
    }
    hover(pointer, target);
    passive_hover(pointer, observed);
}

auto EventRouter::needs_hover(const Pointer &pointer, const InputEvent *next) const -> bool {
    if (!window_focused_ || pointer.kind == PointerKind::Touch || !pointer.inside_window ||
        !(pointer.hit_pending || pointer.hover_dirty))
        return false;
    // Dispatch refreshes all hover targets for this pointer before delivering its move.
    return !next || (next->type != EventType::PointerMove && next->type != EventType::WindowPointerEnter) ||
           next->pointer != pointer.id || next->device != pointer.device;
}

auto EventRouter::hover_pending(const InputEvent *next) const -> bool {
    for (const auto &pointer : pointers_)
        if (needs_hover(pointer, next))
            return true;
    return false;
}

auto EventRouter::flush_hover(const InputEvent *next) -> Result<empty, InputError> {
    if (closed_ || !update_)
        return Err(InputError::Unavailable);
    if (busy_ || !document_.can_route())
        return Err(InputError::Reentrant);
    begin();
    for (auto &pointer : pointers_)
        if (needs_hover(pointer, next))
            update_hover(pointer);
    return end();
}

auto EventRouter::passively_hovered(UiId target, NodeStateKey role) const -> bool {
    const PassiveHoverTarget region { target, Some(role) };
    for (const auto &pointer : pointers_)
        if (pointer.passive_hover == Some(region))
            return true;
    return false;
}

auto EventRouter::hovered(UiId id, PointerKind kind) const -> bool {
    for (const auto &pointer : pointers_)
        if (pointer.kind == kind && pointer.inside_window)
            for (auto target : pointer.hover_path)
                if (target == id)
                    return pointer_available(id);
    return false;
}

auto EventRouter::set_pointer_cursors(UiId target, PointerCursors cursors) -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (!document_.valid(target))
        return Err(InputError::InvalidId);
    auto valid = [](Option<CursorShape> shape) {
        return !shape || unsigned(*shape) <= unsigned(CursorShape::Text);
    };
    if (!valid(cursors.hover) || !valid(cursors.capture))
        return Err(InputError::InvalidEvent);
    const auto entry = pointer_cursors_.get(target.slot);
    if (entry && (*entry)->node == target && (*entry)->cursors == cursors)
        return Ok(empty {});
    if (cursors.hover || cursors.capture)
        (void)pointer_cursors_.insert(target.slot, CursorEntry { target, cursors });
    else if (entry && (*entry)->node == target)
        (void)pointer_cursors_.remove(target.slot);
    if (!busy_ && document_.can_route())
        refresh_pointer_cursor();
    return Ok(empty {});
}

auto EventRouter::clear_native_pointer_cursor() -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || !document_.can_route())
        return Err(InputError::Reentrant);
    if (native_pointer_cursor_)
        (*native_pointer_cursor_)->operator()(None<PointerCursorState>());
    native_pointer_cursor_ = None();
    return Ok(empty {});
}

void EventRouter::refresh_pointer_cursor() {
    if (pointer_cursors_.is_empty() && !pointer_cursor_)
        return;
    Option<PointerCursorState> next;
    if (update_ && window_focused_ && cursor_pointer_) {
        const auto *mouse = pointer(cursor_pointer_->pointer, cursor_pointer_->device);
        if (mouse && mouse->kind == PointerKind::Mouse) {
            const bool captured = mouse->capture.is_some();
            auto target = captured ? mouse->capture : mouse->inside_window ? mouse->hover
                                                                           : None<UiId>();
            while (target) {
                const auto *node = update_->get(*target);
                if (!node || !document_.valid(*target))
                    break;
                const auto entry = pointer_cursors_.get(target->slot);
                if (entry && (*entry)->node == *target) {
                    const auto &policy = (*entry)->cursors;
                    const auto shape = captured && policy.capture ? policy.capture : policy.hover;
                    if (shape) {
                        auto cursor = *shape;
                        if (!captured && cursor == CursorShape::Text && node->text_links_revision)
                            if (auto transform = update_->local_to_surface(*target))
                                if (auto inverse = transform->inverse(); inverse && node->text_link_at(inverse->map(mouse->position)))
                                    cursor = CursorShape::PointingHand;
                        next = Some(PointerCursorState { cursor, captured });
                        break;
                    }
                }
                target = node->parent;
            }
        }
    }
    if (next == pointer_cursor_)
        return;
    pointer_cursor_ = next;
    if (native_pointer_cursor_)
        (*native_pointer_cursor_)->operator()(next);
}

auto EventRouter::long_press_timeout_ns() const -> Serial {
    const auto timeout = native_long_press_timeout_ ? (**native_long_press_timeout_)() : 0;
    return timeout ? timeout : 500'000'000;
}

auto EventRouter::perform_haptic_feedback(HapticFeedback feedback) const -> bool {
    return !closed_ && native_haptic_feedback_ && (**native_haptic_feedback_)(feedback);
}

void EventRouter::capture_native(Pointer &pointer, bool enabled) {
    if (native_capture_.is_none()) {
        pointer.native_capture = NativeCaptureResult::Unsupported;
        return;
    }
    if (!enabled && pointer.kind == PointerKind::Mouse)
        for (const auto &other : pointers_)
            if (other.kind == PointerKind::Mouse && other.capture.is_some())
                return;
    pointer.native_capture = (*native_capture_)->operator()(pointer.kind, enabled);
}

void EventRouter::release(Pointer &pointer, bool shared) {
    auto owners = shared ? arena_.owners({ pointer.device, pointer.id }) : Vec<UiId> {};
    auto previous = pointer.capture.take();
    if (previous.is_some()) {
        arena_.clear_capture({ pointer.device, pointer.id });
        capture_native(pointer, false);
    }
    if (previous.is_some())
        route(*update_, *previous, event(EventType::CaptureLost, pointer), true);
    if (previous.is_some())
        for (auto target : owners)
            if (previous != Some(UiId(target)))
                route(*update_, target, event(EventType::CaptureLost, pointer), true);
    pointer.capture_registration = 0;
}

void EventRouter::cancel(Pointer &pointer, CancelReason reason) {
    auto owners = arena_.owners({ pointer.device, pointer.id });
    auto target = pointer.relinquished                ? None<UiId>()
                  : pointer.capture.is_some()         ? pointer.capture
                  : pointer.sequence_target.is_some() ? pointer.sequence_target
                                                      : pointer.hover;
    auto was_down = pointer.buttons != 0 || pointer.contact;
    pointer.buttons = 0;
    pointer.contact = false;
    refresh_contacts();
    sharing_ = owners.len() > usize(1);
    shared_targets_.clear();
    for (auto value : owners)
        shared_targets_.push(UiId(value));
    if (target.is_some() && (was_down || pointer.capture.is_some())) {
        auto cancelled = event(EventType::PointerCancel, pointer);
        cancelled.cancel_reason = reason;
        route(*update_, *target, cancelled);
        for (auto value : owners)
            if (target != Some(UiId(value)))
                route(*update_, value, cancelled);
    }
    sharing_ = false;
    shared_targets_.clear();
    release(pointer);
    if (update_.is_some())
        arena_.end({ pointer.device, pointer.id }, *update_, contacts_.as_slice(), reason);
    pointer.claimed = false;
    pointer.relinquished = false;
    pointer.sequence_target = None();
    pointer.recipients.clear();
}

void EventRouter::change_focus(Option<UiId> target, CancelReason text_reason, FocusOrigin origin, Option<Serial> link, FocusReveal reveal) {
    auto link_focus = target && !link && focus_ == target ? text_link_focus_ : None<TextLinkFocus>();
    if (target && (link || focus_ != target))
        link_focus = text_link_target(*target, link);
    if (focus_ == target && text_link_focus_ == link_focus) {
        if (target && (origin == FocusOrigin::Keyboard || origin == FocusOrigin::Pointer) && origin != focus_origin_) {
            focus_origin_ = origin;
            focus_dirty_ = true;
        }
        return;
    }
    if (focus_revision_ == ~Serial {})
        rstd::panic("vui focus revision exhausted");
    ++focus_revision_;
    // Revealing a pointer target can move it away from the press before release.
    focus_reveal_ = origin == FocusOrigin::Pointer ? FocusReveal::PreserveScroll : reveal;
    clipboard_pending_.retain([](const ClipboardPending &request) {
        return !request.focus_revision;
    });
    const auto old = focus_;
    if (old != target) {
        cancel_text_input(text_reason);
        remember_focus_exit(old, target);
        focus_ = target;
        if (target)
            scopes_.remember_focus(*update_, *target);
        focus_captured_ = false;
    }
    text_link_focus_ = link_focus;
    focus_origin_ = target ? origin : FocusOrigin::Programmatic;
    focus_dirty_ = true;
    if (old == target)
        return;
    if (old.is_some())
        route(*update_, *old, { EventType::FocusLost }, true);
    if (target.is_some())
        route(*update_, *target, { EventType::FocusGained }, true);
}

auto EventRouter::focus_state(UiId target) const -> FocusState {
    if (!update_ || !focus_)
        return {};
    const bool active = *focus_ == target;
    const bool within = active || input_descendant(*update_, target, *focus_);
    return { active, within, active && focus_captured_, active && focus_origin_ == FocusOrigin::Keyboard, active ? focused_text_link(target) : None<Serial>(), within ? focus_origin_ : FocusOrigin::Programmatic };
}

auto EventRouter::change_focus_capture(UiId target, bool captured) -> Result<empty, InputError> {
    if (closed_ || !controls_ || !window_focused_ || !update_)
        return Err(InputError::Unavailable);
    if (resolving_focus_ || (!busy_ && !document_.can_route()))
        return Err(InputError::Reentrant);
    if (!focus_ || *focus_ != target || !focus_eligible(*update_, target))
        return Err(InputError::InvalidSequence);
    if (focus_captured_ == captured)
        return Ok(empty {});
    const bool standalone = !busy_;
    if (standalone)
        begin();
    focus_captured_ = captured;
    focus_dirty_ = true;
    if (standalone)
        return end();
    return Ok(empty {});
}

auto EventRouter::apply_focus_request(Option<UiId> target, FocusDirection direction, bool force, Option<UiId> scope,
                                      FocusOrigin origin, Option<Serial> link)
    -> Result<empty, InputError> {
    if (link && (!target || !text_link_target(*target, link) || !focus_eligible(*update_, *target)))
        return Err(InputError::InvalidId);
    if (link && focus_captured_ && !force && link != focused_text_link(*target))
        return Err(InputError::FocusCaptured);
    if (focus_ == target) {
        if (!target)
            scopes_.forget_focus();
        change_focus(target, CancelReason::FocusLost, origin, link);
        return Ok(empty {});
    }
    if (focus_captured_ && !force)
        return Err(InputError::FocusCaptured);
    if (!force) {
        const auto destination = resolve_focus_request(target, direction);
        if (destination.kind == FocusDestination::Kind::Cancel)
            return Err(InputError::FocusCancelled);
        if (destination.kind == FocusDestination::Kind::Target) {
            if (target != Some(destination.target))
                link = None();
            target = Some(UiId(destination.target));
        }
    }
    if (target && (!focus_eligible(*update_, *target) || (scope && !input_descendant(*update_, *scope, *target))))
        return Err(InputError::InvalidId);
    if (!target)
        scopes_.forget_focus();
    change_focus(target, CancelReason::FocusLost, origin, link);
    return Ok(empty {});
}

void EventRouter::update_input_mode(InputMode mode) {
    if (input_mode_ != mode) {
        input_mode_ = mode;
        if (focus_ && !focus_eligible(*update_, *focus_))
            change_focus(None());
    }
}

void EventRouter::cancel_subtree_inputs(UiId root, bool current) {
    if (!update_.is_some() || !update_->get(root))
        return;
    auto affected = [&](UiId target) {
        if (!current)
            return input_descendant(*update_, root, target);
        auto descendant = document_.is_descendant(root, target);
        return descendant.is_ok() && descendant.unwrap();
    };
    for (auto &pointer : pointers_) {
        bool cancel_pointer = (pointer.capture && affected(*pointer.capture)) ||
                              (pointer.sequence_target && affected(*pointer.sequence_target));
        for (auto owner : arena_.owners({ pointer.device, pointer.id }))
            cancel_pointer |= affected(owner);
        if (cancel_pointer)
            cancel(pointer, CancelReason::Explicit);
    }
    if (focus_ && affected(*focus_))
        change_focus({}, CancelReason::Explicit);
    auto cancelled = arena_.cancel_subtree(root, *update_, contacts_.as_slice(), current);
    if (cancelled.is_err())
        failure_ = Some(cancelled.unwrap_err());
}

auto EventRouter::text_client_entry(UiId client) const -> const TextClientEntry * {
    for (const auto &entry : text_clients_)
        if (entry.client == client)
            return &entry;
    return nullptr;
}

auto EventRouter::text_client_entry(UiId client) -> TextClientEntry * {
    return const_cast<TextClientEntry *>(static_cast<const EventRouter &>(*this).text_client_entry(client));
}

auto EventRouter::current_text_state() const -> Option<TextInputState> {
    if (text_request_.is_none() || text_client_.is_none())
        return None();
    const auto *entry = text_client_entry(*text_client_);
    if (entry && !entry->secure && !text_request_->secure)
        return Some(TextInputState { *text_request_, TextSurrounding(entry->surrounding), entry->cause, entry->composition });
    return Some(TextInputState { *text_request_ });
}

void EventRouter::notify_text_input(bool force) {
    if (native_text_state_.is_some()) {
        auto state = current_text_state();
        if (!force && ((state.is_none() && delivered_text_state_.is_none()) ||
                       (state.is_some() && delivered_text_state_.is_some() && *state == *delivered_text_state_)))
            return;
        delivered_text_state_ = state.is_some() ? Some(TextInputState(*state)) : None<TextInputState>();
        text_result_ = (*native_text_state_)->operator()(rstd::move(state));
    } else {
        delivered_text_state_ = None();
        text_result_ = native_text_input_.is_some() ? (*native_text_input_)->operator()(text_request_)
                                                    : NativeTextInputResult::Unsupported;
    }
}

void EventRouter::dispatch_text_cancelled(UiId client, CancelReason reason) {
    auto controls = rstd::exchange(controls_, false);
    InputEvent event;
    event.type = EventType::TextInputCancelled;
    event.cancel_reason = reason;
    route(*update_, client, event, true);
    controls_ = controls;
}

void EventRouter::cancel_text_input(CancelReason reason) {
    if (text_client_.is_none())
        return;
    auto client = *text_client_;
    if (auto *entry = text_client_entry(client))
        entry->composition = {};
    text_client_ = None();
    text_request_ = None();
    notify_text_input(true);
    dispatch_text_cancelled(client, reason);
}

void EventRouter::refresh_text_input(bool force) {
    Option<UiId> client;
    Option<Rect> area;
    const auto *node = update_.is_some() && focus_.is_some() ? update_->get(*focus_) : nullptr;
    if (window_focused_ && node && node->text_input_area.is_some() && eligible(*update_, *focus_, false)) {
        auto matrix = update_->local_to_surface(*focus_);
        if (matrix.is_ok() && matrix.unwrap().inverse().is_some()) {
            auto rect = *node->text_input_area;
            Point points[] { matrix.unwrap().map({ rect.x, rect.y }), matrix.unwrap().map({ rect.x + rect.width, rect.y }), matrix.unwrap().map({ rect.x, rect.y + rect.height }), matrix.unwrap().map({ rect.x + rect.width, rect.y + rect.height }) };
            Scalar left = points[0].x, top = points[0].y, right = left, bottom = top;
            for (auto point : points) {
                left = rstd::cmp::min(left, point.x);
                top = rstd::cmp::min(top, point.y);
                right = rstd::cmp::max(right, point.x);
                bottom = rstd::cmp::max(bottom, point.y);
            }
            Rect mapped { left, top, right - left, bottom - top };
            if (mapped.valid()) {
                client = focus_;
                area = Some(mapped);
            }
        }
    }
    if (client != text_client_)
        cancel_text_input(CancelReason::Explicit);
    if (client.is_none())
        return;
    const auto action = node->text_input_action;
    auto *entry = text_client_entry(*client);
    const bool secure = entry && entry->secure;
    const bool restart = text_request_ && (text_request_->action != action || text_request_->secure != secure);
    if (restart && entry)
        entry->composition = {};
    TextInputRequest request { text_request_ && !restart ? text_request_->session : new_session(), *area, action, secure };
    if (!force && text_request_ == Some(request) && native_text_state_.is_none())
        return;
    text_client_ = client;
    text_request_ = Some(request);
    const bool resend = entry && rstd::exchange(entry->resend, false);
    notify_text_input(force || resend);
    if (restart)
        dispatch_text_cancelled(*client, CancelReason::Explicit);
}

void EventRouter::apply_transfer(const OwnershipChange &change) {
    auto state = pointer(change.pointer.pointer, change.pointer.device);
    if (!state)
        return;
    if (change.additional) {
        route(*update_, change.target, event(EventType::CaptureGained, *state), true);
        return;
    }
    auto old = state->capture.is_some() ? state->capture : state->sequence_target;
    sharing_ = change.previous.len() > usize(1);
    shared_targets_.clear();
    for (auto target : change.previous)
        shared_targets_.push(UiId(target));
    if (old.is_some() && *old != change.target) {
        auto cancelled = event(EventType::PointerCancel, *state);
        cancelled.cancel_reason = CancelReason::Superseded;
        route(*update_, *old, cancelled);
    }
    for (auto target : change.previous)
        if (old != Some(UiId(target)) && target != change.target) {
            auto cancelled = event(EventType::PointerCancel, *state);
            cancelled.cancel_reason = CancelReason::Superseded;
            route(*update_, target, cancelled);
            route(*update_, target, event(EventType::CaptureLost, *state), true);
        }
    sharing_ = false;
    shared_targets_.clear();
    release(*state, false);
    state->capture = Some(UiId(change.target));
    state->claimed = true;
    state->relinquished = false;
    capture_native(*state, true);
    route(*update_, change.target, event(EventType::CaptureGained, *state), true);
}

void EventRouter::drain() {
    auto releasing = rstd::exchange(releases_, Vec<Vec<PointerKey>> {});
    for (const auto &pointers : releasing) {
        bool valid { true };
        for (auto key : pointers)
            valid &= arena_.has_stream(key) && pointer(key.pointer, key.device);
        if (!valid) {
            failure_ = Some(InputError::InvalidSequence);
            continue;
        }
        for (auto key : pointers) {
            auto state = pointer(key.pointer, key.device);
            auto owners = arena_.owners(key);
            sharing_ = owners.len() > usize(1);
            shared_targets_.clear();
            for (auto target : owners)
                shared_targets_.push(UiId(target));
            auto cancelled = event(EventType::PointerCancel, *state);
            cancelled.cancel_reason = CancelReason::Explicit;
            if (owners.is_empty() && state->sequence_target.is_some())
                route(*update_, *state->sequence_target, cancelled);
            for (auto target : owners)
                route(*update_, target, cancelled);
            sharing_ = false;
            shared_targets_.clear();
            release(*state);
            arena_.release(key, *update_, contacts_.as_slice());
            state->claimed = true;
            state->relinquished = true;
            state->recipients.clear();
        }
    }
    for (usize i {}; i < commands_.len(); ++i) {
        auto command = commands_[i];
        if (command.type == CommandType::CancelSubtree) {
            cancel_subtree_inputs(*command.target);
        } else if (command.type == CommandType::ControlAction) {
            const auto id = *command.target;
            if (input_current_mount(document_, *update_, id) && update_->get(id)->mount_generation == command.registration)
                route(*update_, id, command.input, true);
        } else if (command.type == CommandType::Focus) {
            auto result = apply_focus_request(command.target, command.direction, command.force_focus, {}, command.focus_origin, command.text_link);
            if (command.report_focus_refusal && result.is_err() && !failure_)
                failure_ = Some(result.unwrap_err());
        } else if (command.type == CommandType::RestartText) {
            if (command.target == text_client_) {
                if (auto *entry = text_client_entry(*text_client_))
                    entry->composition = {};
                text_request_->session = new_session();
                notify_text_input(true);
                dispatch_text_cancelled(*text_client_, CancelReason::Explicit);
            }
        } else if (auto *state = pointer(command.pointer, command.device)) {
            if (command.type == CommandType::Release) {
                if (state->capture == command.target)
                    release(*state);
            } else if (state->buttons || state->contact) {
                const bool changed = state->capture != command.target;
                if (changed)
                    release(*state);
                if (command.capture_mode == PointerCaptureMode::Exclusive) {
                    auto reserved = arena_.capture({ command.device, command.pointer }, *update_, contacts_.as_slice());
                    if (reserved.is_err()) {
                        failure_ = Some(reserved.unwrap_err());
                        continue;
                    }
                }
                if (changed || !state->claimed || state->relinquished)
                    state->capture_registration = command.registration;
                if (changed) {
                    state->capture = command.target;
                    capture_native(*state, true);
                    route(*update_, *command.target, event(EventType::CaptureGained, *state), true);
                }
            }
        }
    }
    commands_.clear();
    auto pending = rstd::exchange(transfers_, Vec<Transfer> {});
    for (auto &transfer : pending) {
        auto changed =
            arena_.transfer(transfer.participant, transfer.pointers.as_slice(), *update_, contacts_.as_slice());
        if (changed.is_err()) {
            failure_ = Some(changed.unwrap_err());
            continue;
        }
        for (const auto &change : changed.unwrap())
            apply_transfer(change);
    }
}

void EventRouter::begin() {
    busy_ = true;
    scope_ = Some(document_.acquire_route().unwrap());
    failure_ = None();
}

void EventRouter::prune_availability() {
    auto revision = document_.bindings().disconnect_revision();
    if (disconnected_revision_ == revision)
        return;
    disconnected_revision_ = revision;
    auto prune = [this](auto &observers) {
        auto before = observers.len();
        observers.retain([](const auto &observer) {
            return observer.guard.alive();
        });
        availability_index_dirty_ |= before != observers.len();
    };
    prune(pointer_observers_);
    prune(input_observers_);
    focus_observers_.retain([](const auto &observer) {
        return observer.guard.alive();
    });
}

void EventRouter::index_availability() {
    if (!availability_index_dirty_)
        return;
    availability_index_.clear();
    auto index = [this](const auto &observers, bool pointer) {
        for (usize i {}; i < observers.len(); ++i) {
            auto slot = observers[i].target.slot;
            if (auto found = availability_index_.get_mut(slot))
                (**found).push({ i, pointer });
            else {
                Vec<ObserverIndex> entries;
                entries.push({ i, pointer });
                availability_index_.insert(slot, rstd::move(entries));
            }
        }
    };
    index(pointer_observers_, true);
    index(input_observers_, false);
    availability_index_dirty_ = false;
}

void EventRouter::select_availability(slice<UiId> roots, const InputSnapshot *next) {
    if (roots.is_empty() || (pointer_observers_.is_empty() && input_observers_.is_empty()))
        return;
    index_availability();
    auto select = [&](UiId id) {
        if (auto bucket = availability_index_.get(id.slot)) {
            for (const auto &entry : **bucket) {
                if (entry.pointer && pointer_observers_[entry.index].target == id)
                    pending_pointer_.push(usize(entry.index));
                else if (!entry.pointer && input_observers_[entry.index].target == id)
                    pending_input_.push(usize(entry.index));
            }
        }
    };
    // A moved or detached target can be below a different root in each tree.
    auto walk = [&](auto lookup) {
        rstd::collections::HashSet<Index> visited;
        auto visit = [&](auto &self, UiId id) -> void {
            const auto *node = lookup(id);
            if (!node)
                return;
            if (roots.len() > usize(1) && !visited.insert(id.slot))
                return;
            select(id);
            for (auto child : node->children)
                self(self, child);
        };
        for (auto root : roots)
            visit(visit, root);
    };
    for (auto root : roots)
        select(root); // The slot may already have been destroyed in every tree.
    walk([&](UiId id) {
        return document_.resolve(id);
    });
    if (update_)
        walk([&](UiId id) {
            return update_->get(id);
        });
    if (next && (!update_ || update_->input_eligibility_revision() != next->input_eligibility_revision() ||
                 update_->layout_revision() != next->layout_revision()))
        walk([&](UiId id) {
            return next->get(id);
        });
}

void EventRouter::dispatch_availability(auto &observers, UiWork stage, auto read, Vec<usize> *selected) {
    auto probes = document_.active_work_probes_;
    auto work = UiWorkProbes::span(probes, stage);
    auto counts = probes ? &probes->counts(stage) : nullptr;
    auto notify = [&](auto &observer) {
        if (!observer.guard.alive())
            return;
        if (counts)
            ++counts->checked;
        auto available = read(observer.target);
        if (available != observer.available) {
            if (counts)
                ++counts->changed;
            observer.available = available;
            observer.changed->operator()(available);
        }
        if (!document_.valid(observer.target))
            observer.guard.disconnect();
    };
    if (!selected) {
        for (auto &observer : observers)
            notify(observer);
    } else {
        rstd::slice_::sort_unstable_by(selected->as_mut_slice().as_mut_ref(),
                                       [](usize a, usize b) {
                                           return a < b;
                                       });
        usize previous = observers.len();
        for (auto i : *selected) {
            if (previous != i)
                notify(observers[i]);
            previous = i;
        }
    }
}

void EventRouter::synchronize_availability(const InputSnapshot *next) {
    const auto live = document_.input_eligibility_revision();
    const auto previous_live = rstd::exchange(live_availability_revision_, live);
    availability_dirty_ |= update_.is_none();
    if (availability_dirty_ || (pointer_observers_.is_empty() && input_observers_.is_empty()))
        return;

    const auto before = update_->input_eligibility_revision();
    const auto after = next ? next->input_eligibility_revision() : before;
    auto collect = [&](Serial from, Serial to) {
        if (from == to || availability_dirty_)
            return;
        auto roots = document_.input_eligibility_changes_since(from, to);
        if (roots)
            select_availability(roots->as_slice(), next);
        else
            availability_dirty_ = true;
    };
    collect(previous_live, live);
    if (before != previous_live || after != live)
        collect(before, after);
}

auto EventRouter::end() -> Result<empty, InputError> {
    const bool all = rstd::exchange(availability_dirty_, false);
    if (all || !pending_pointer_.is_empty())
        dispatch_availability(
            pointer_observers_,
            UiWork::PointerAvailability,
            [this](UiId id) {
                return pointer_available(id);
            },
            all ? nullptr : &pending_pointer_);
    if (all || !pending_input_.is_empty())
        dispatch_availability(
            input_observers_,
            UiWork::InputAvailability,
            [this](UiId id) {
                return input_availability(id);
            },
            all ? nullptr : &pending_input_);
    pending_pointer_.clear();
    pending_input_.clear();
    prune_availability();
    drain();
    for (unsigned pass {}; focus_dirty_ && pass < 256; ++pass) {
        focus_dirty_ = false;
        dispatch_availability(focus_observers_, UiWork::FocusAvailability, [this](UiId id) {
            return focus_state(id);
        });
        focus_observers_.retain([](const auto &observer) {
            return observer.guard.alive();
        });
        drain();
    }
    if (focus_dirty_) {
        focus_dirty_ = false;
        failure_ = Some(InputError::Limit);
    }
    refresh_text_input();
    refresh_pointer_cursor();
    scope_ = None();
    activation_ = 0;
    busy_ = false;
    if (prune_requested_)
        prune_routes();
    return failure_.is_some() ? Result<empty, InputError>(Err(*failure_)) : Result<empty, InputError>(Ok(empty {}));
}

auto EventRouter::expired_receivers() const -> bool {
    auto probes = document_.active_work_probes_;
    auto work = UiWorkProbes::span(probes, UiWork::PollInputReceivers);
    auto counts = probes ? &probes->counts(UiWork::PollInputReceivers) : nullptr;
    for (const auto &guard : polled_routes_) {
        if (counts)
            ++counts->checked;
        if (!guard.alive()) {
            if (counts)
                ++counts->changed;
            return true;
        }
    }
    auto expired = arena_.expired_participant(counts ? &counts->checked : nullptr);
    if (counts)
        counts->changed += expired;
    return expired;
}

void EventRouter::prune_routes() {
    // Synchronization delivers capture loss before pruning the dead receiver's route.
    for (const auto &pointer : pointers_)
        if (pointer.capture && !capture_registration_alive(pointer))
            return;
    prune_requested_ = false;
    auto probes = document_.active_work_probes_;
    auto work = UiWorkProbes::span(probes, UiWork::PruneRoutes);
    const auto before = handlers_.len() + behaviors_.len();
    auto other_entries = [&] {
        return text_clients_.len() + focus_policies_.len() + focus_observers_.len() + wheel_pass_through_.len();
    };
    const auto other = other_entries();
    polled_routes_.clear();
    auto keep_binding = [&](const Option<BindingGuard> &guard) {
        if (!guard)
            return true;
        if (!guard->alive())
            return false;
        watch_route_guard(*guard);
        return true;
    };
    handlers_.retain([&](const auto &handler) {
        if (!document_.valid(handler->target) && handler->owns_binding && handler->binding.is_some())
            handler->binding->disconnect();
        return handler->active && document_.valid(handler->target) && keep_binding(handler->binding);
    });
    behaviors_.retain([&](const auto &behavior) {
        if (!document_.valid(behavior->target) && behavior->binding.is_some())
            behavior->binding->disconnect();
        return document_.valid(behavior->target) && keep_binding(behavior->binding);
    });
    text_clients_.retain([&](const auto &entry) {
        return document_.valid(entry.client);
    });
    pointer_cursors_.retain([&](const auto &, const auto &entry) {
        return document_.valid(entry.node);
    });
    text_link_actions_.retain([&](const auto &, const auto &entry) {
        return entry.guard.alive() && document_.valid(entry.node);
    });
    focus_policies_.retain([&](const auto &policy) {
        return document_.valid(policy.node);
    });
    focus_observers_.retain([&](const auto &observer) {
        if (!document_.valid(observer.target) && !observer.available.has_focus)
            observer.guard.disconnect();
        return observer.guard.alive();
    });
    wheel_pass_through_.retain([&](const auto &entry) {
        if (!document_.valid(entry.target))
            entry.guard.disconnect();
        return entry.guard.alive();
    });
    const auto removed = before - handlers_.len() - behaviors_.len();
    routes_dirty_ |= removed != usize();
    if (probes) {
        auto &counts = probes->counts(UiWork::PruneRoutes);
        counts.checked += (before + other).to_primitive();
        counts.changed += (removed + other - other_entries()).to_primitive();
    }
}

auto EventRouter::command(Command value) -> Result<empty, InputError> {
    if (resolving_focus_ || (!busy_ && !document_.can_route() && value.type != CommandType::CancelSubtree))
        return Err(InputError::Reentrant);
    if (closed_)
        return Err(InputError::Unavailable);
    if (!update_.is_some() || (value.type != CommandType::CancelSubtree && (!controls_ || !window_focused_)))
        return Err(InputError::Unavailable);
    if (value.type == CommandType::CancelSubtree && (!value.target || !update_->get(*value.target)))
        return Err(InputError::InvalidId);
    if (value.type == CommandType::ControlAction) {
        if (!value.target || !input_current_mount(document_, *update_, *value.target))
            return Err(InputError::InvalidId);
        auto node = update_->get(*value.target);
        if (node->mount_generation != value.registration || !node->enabled || !node->properties.visible)
            return Err(InputError::InvalidId);
    } else if (value.type == CommandType::Focus) {
        if (focus_captured_ && focus_ != value.target && !value.force_focus)
            return Err(InputError::FocusCaptured);
        if (value.target && !focus_request_eligible(*update_, *value.target))
            return Err(InputError::InvalidId);
    } else if (value.type != CommandType::CancelSubtree && value.target.is_some() &&
               !eligible(*update_, *value.target, value.type == CommandType::Capture || value.type == CommandType::Release, true))
        return Err(InputError::InvalidId);
    if (value.type == CommandType::Capture || value.type == CommandType::Release) {
        auto state = pointer(value.pointer, value.device);
        if (!state || (value.type == CommandType::Capture && !state->buttons && !state->contact))
            return Err(InputError::InvalidSequence);
        if (value.type == CommandType::Capture && value.capture_mode == PointerCaptureMode::Exclusive &&
            !arena_.can_capture({ value.device, value.pointer }))
            return Err(InputError::InvalidSequence);
    }
    if (commands_.len() >= usize(256)) {
        failure_ = Some(InputError::Limit);
        return Err(InputError::Limit);
    }
    value.report_focus_refusal &= !busy_;
    commands_.push(rstd::move(value));
    if (!busy_ && document_.can_route()) {
        begin();
        return end();
    }
    return Ok(empty {});
}

auto EventRouter::capture_registration_alive(const Pointer &pointer) -> bool {
    if (!pointer.capture || !pointer.capture_registration)
        return true;
    auto row = node_routes(*pointer.capture);
    if (row)
        for (auto index : row->behaviors) {
            const auto &entry = behaviors_[index];
            if (entry->target == *pointer.capture && entry->registration == pointer.capture_registration)
                return !entry->binding || entry->binding->alive();
        }
    if (row)
        for (auto index : row->handlers) {
            const auto &entry = handlers_[index];
            if (entry->target == *pointer.capture && entry->registration == pointer.capture_registration)
                return entry->active && (!entry->binding || entry->binding->alive());
        }
    return false;
}

auto EventRouter::refresh_arena_capture(Pointer &pointer) -> bool {
    if (!pointer.capture || !pointer.claimed || pointer.relinquished || pointer.capture_registration)
        return true;
    const PointerKey key { pointer.device, pointer.id };
    const auto owner = arena_.primary_owner(key);
    if (!owner)
        return false;
    if (pointer.capture != owner) {
        const auto previous = *pointer.capture;
        pointer.capture = owner;
        for (auto target : arena_.owners(key))
            if (target == previous)
                return true;
        route(*update_, previous, event(EventType::CaptureLost, pointer), true);
    }
    return true;
}

auto EventRouter::same_mount(const InputSnapshot &next, UiId id, bool pointer) const -> bool {
    auto before = update_->get(id), after = next.get(id);
    return before && after && before->mount_generation == after->mount_generation &&
           (pointer ? eligible(next, id, true) : focus_eligible(next, id));
}

auto EventRouter::check_behavior_registration() const -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || document_.routing())
        return Err(InputError::Reentrant);
    return Ok(empty {});
}

auto EventRouter::check_behavior_slot(UiId target, NodeStateKey role, const BehaviorEdit *edit) const
    -> Result<empty, InputError> {
    for (const auto &entry : behaviors_)
        if (entry->target == target && entry->role == role && (entry->binding.is_none() || entry->binding->alive()))
            return Err(InputError::InvalidSequence);
    if (edit)
        for (const auto &entry : edit->entries_)
            if (entry->target == target && entry->role == role)
                return Err(InputError::InvalidSequence);
    const auto staged = edit ? edit->entries_.len() : usize();
    if (behaviors_.len() + staged >= usize(65536))
        return Err(InputError::Limit);
    return Ok(empty {});
}

void EventRouter::stage_behavior(BehaviorEdit &edit, Box<BehaviorEntry> entry) {
    auto *staged = entry.get();
    edit.entries_.push(rstd::move(entry));
    if (staged->binding)
        edit.bindings_.push(BindingGuard(*staged->binding));
    behaviors_.reserve(edit.entries_.len());
}

auto EventRouter::reserve_handler(UiId target) -> Result<ConnectionId, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (!document_.valid(target))
        return Err(InputError::InvalidId);
    if (next_handler_ == ~Serial {} || handlers_.len() >= usize(65536))
        return Err(InputError::Limit);
    routes_dirty_ = true;
    return Ok(ConnectionId { owner_, next_handler_++ });
}

void EventRouter::add_handler(rstd::rc::Rc<Handler> handler, ScopeAccess access) {
    handler.get()->access = access;
    handler.get()->group = registration_group_;
    handlers_.push(rstd::move(handler));
    if (group_registered_)
        *group_registered_ = true;
}

void EventRouter::bind_handler(ConnectionId id, const BindingGuard &guard, bool owns_binding) {
    for (auto &handler : handlers_)
        if (handler->id == id) {
            handler.get()->binding = Some(BindingGuard(guard));
            if (owns_binding)
                handler.get()->owns_binding = true;
            watch_route_guard(guard);
        }
}

auto EventRouter::retire_behavior(BehaviorEdit &edit, UiId target, NodeStateKey role, bool include_group)
    -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || document_.routing())
        return Err(InputError::Reentrant);
    if (!document_.valid(target))
        return Err(InputError::InvalidId);
    const auto group = include_group ? role.instance : Serial {};
    bool registered = group && arena_.has_registration_group(group);
    for (const auto &entry : behaviors_)
        registered |= (entry->target == target && entry->role == role) || (group && entry->group == group);
    if (group && !registered)
        for (const auto &entry : handlers_)
            registered |= entry->group == group;
    if (!registered)
        return Ok(empty {});
    for (auto &entry : edit.retired_)
        if (entry.target == target && entry.key == role) {
            entry.include_group |= include_group;
            return Ok(empty {});
        }
    edit.retired_.push({ target, role, include_group });
    return Ok(empty {});
}

auto EventRouter::prepare_behavior_order(BehaviorEdit &edit, UiId target, Vec<NodeStateKey> roles)
    -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || document_.routing())
        return Err(InputError::Reentrant);
    if (target.session != document_.session())
        return Err(InputError::InvalidId);
    for (usize i {}; i < roles.len(); ++i) {
        for (usize j {}; j < i; ++j)
            if (roles[i] == roles[j])
                return Err(InputError::InvalidSequence);
        bool found {};
        for (const auto &entry : edit.entries_)
            found |= entry->target == target && entry->role == roles[i];
        for (const auto &entry : behaviors_)
            found |= entry->target == target && entry->role == roles[i] &&
                     (entry->binding.is_none() || entry->binding->alive());
        for (const auto &entry : edit.retired_)
            if (entry.target == target && entry.key == roles[i])
                found = false;
        if (!found)
            return Err(InputError::InvalidId);
    }
    edit.orders_.push({ target, rstd::move(roles) });
    return Ok(empty {});
}

auto EventRouter::cancel_retiring_registrations(slice<BehaviorEntry *> retiring_behaviors,
                                                slice<Handler *> retiring_handlers, slice<Serial> groups)
    -> Result<empty, InputError> {
    index_routes();
    begin();
    if (!groups.is_empty()) {
        auto retired = arena_.retire_registrations(groups, *update_, contacts_.as_slice());
        if (retired.is_err())
            failure_ = Some(retired.unwrap_err());
    }
    auto send_cancel = [&](auto &registration, const PointerRecipient &recipient, const Pointer &pointer) {
        path(*update_, recipient.current, route_nodes_);
        if (route_nodes_.is_empty())
            return;
        auto input = event(EventType::PointerCancel, pointer);
        input.cancel_reason = CancelReason::Detached;
        RoutedEvent cancelled { input, recipient.target, recipient.current, recipient.phase, local(*update_, route_nodes_.as_slice(), route_nodes_.len() - usize(1), input.position), update_->revision() };
        bool stopped {}, prevented {};
        Point remaining {};
        EventContext context(*this, cancelled, stopped, prevented, remaining);
        context.retiring_ = true;
        if constexpr (requires { registration.input_position; }) {
            if (registration.input_position) {
                const auto *node = update_->get(recipient.current);
                const auto *region = node && node->modifier_hit ? node->modifier_hit->find(registration.role) : nullptr;
                invoke_positioned(registration, context, cancelled, region, false);
                return;
            }
        }
        registration.invoke(context, cancelled);
    };
    for (auto &pointer : pointers_) {
        auto owns_capture = [&](const auto &registrations) {
            for (const auto *entry : registrations)
                if (entry->registration == pointer.capture_registration)
                    return true;
            return false;
        };
        if (!refresh_arena_capture(pointer) ||
            (pointer.capture_registration && (owns_capture(retiring_behaviors) || owns_capture(retiring_handlers)))) {
            cancel(pointer, CancelReason::Detached);
            continue;
        }
        for (auto *entry : retiring_behaviors)
            if (!entry->binding || entry->binding->alive())
                for (const auto &recipient : pointer.recipients)
                    if (recipient.registration == entry->registration)
                        send_cancel(*entry, recipient, pointer);
        for (auto *entry : retiring_handlers)
            if (entry->active && entry->type == EventType::PointerCancel && (!entry->binding || entry->binding->alive()))
                for (const auto &recipient : pointer.recipients)
                    if (recipient.group == entry->group && recipient.current == entry->target && recipient.phase == entry->phase) {
                        send_cancel(*entry, recipient, pointer);
                        break;
                    }
        pointer.recipients.retain([&](const PointerRecipient &recipient) {
            for (auto group : groups)
                if (group == recipient.group)
                    return false;
            for (const auto *entry : retiring_behaviors)
                if (entry->registration == recipient.registration)
                    return false;
            return true;
        });
    }
    return end();
}

auto EventRouter::publish_behaviors(BehaviorEdit edit) -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || !document_.can_route())
        return Err(InputError::Reentrant);
    if (edit.retired_.is_empty() && edit.entries_.is_empty() && edit.orders_.is_empty())
        return Ok(empty {});
    for (const auto &entry : edit.entries_)
        if (!document_.valid(entry->target))
            return Err(InputError::InvalidId);
    for (const auto &entry : edit.retired_)
        if (!document_.valid(entry.target))
            return Err(InputError::InvalidId);
    for (const auto &entry : edit.orders_)
        if (!document_.valid(entry.target))
            return Err(InputError::InvalidId);
    Vec<Serial> groups;
    for (const auto &role : edit.retired_)
        if (role.include_group && role.key.instance)
            groups.push(Serial(role.key.instance));
    auto retiring_group = [&](Serial group) {
        for (auto retired : groups)
            if (retired == group)
                return true;
        return false;
    };
    auto retiring_behavior = [&](const BehaviorEntry &entry) {
        if (retiring_group(entry.group))
            return true;
        for (const auto &role : edit.retired_)
            if (entry.target == role.target && entry.role == role.key)
                return true;
        return false;
    };
    Option<InputError> failure;
    if (!edit.retired_.is_empty() && update_.is_some()) {
        Vec<BehaviorEntry *> retiring_behaviors;
        Vec<Handler *> retiring_handlers;
        for (auto &entry : behaviors_)
            if (retiring_behavior(*entry))
                retiring_behaviors.push(entry.get());
        for (auto &entry : handlers_)
            if (entry->active && retiring_group(entry->group))
                retiring_handlers.push(entry.get());
        auto cancelled = cancel_retiring_registrations(retiring_behaviors.as_slice(), retiring_handlers.as_slice(), groups.as_slice());
        if (cancelled.is_err())
            failure = Some(cancelled.unwrap_err());
    }
    if (!edit.retired_.is_empty()) {
        behaviors_.retain([&](const auto &entry) {
            if (!retiring_behavior(*entry))
                return true;
            if (entry->binding.is_some())
                entry->binding->disconnect();
            return false;
        });
        handlers_.retain([&](const auto &entry) {
            if (!retiring_group(entry->group))
                return true;
            if (entry->owns_binding && entry->binding)
                entry->binding->disconnect();
            return false;
        });
    }
    for (auto &entry : edit.entries_) {
        if (entry->binding)
            watch_route_guard(*entry->binding);
        behaviors_.push(rstd::move(entry));
    }
    for (const auto &order : edit.orders_) {
        usize cursor {};
        auto selected = [&](const BehaviorEntry &entry) {
            if (entry.target != order.target)
                return false;
            for (auto role : order.roles)
                if (entry.role == role)
                    return true;
            return false;
        };
        for (auto role : order.roles) {
            while (cursor < behaviors_.len() && !selected(*behaviors_[cursor]))
                ++cursor;
            auto desired = cursor;
            while (desired < behaviors_.len() &&
                   !(behaviors_[desired]->target == order.target && behaviors_[desired]->role == role))
                ++desired;
            if (cursor < behaviors_.len() && desired < behaviors_.len() && cursor != desired) {
                auto previous = rstd::move(behaviors_[cursor]);
                behaviors_[cursor] = rstd::move(behaviors_[desired]);
                behaviors_[desired] = rstd::move(previous);
            }
            ++cursor;
        }
    }
    routes_dirty_ = true;
    prune_requested_ |= !edit.retired_.is_empty();
    edit.published_ = true;
    return failure.is_some() ? Result<empty, InputError>(Err(*failure)) : Result<empty, InputError>(Ok(empty {}));
}

EventRouter::~EventRouter() {
    if (native_text_input_.is_some() && text_request_.is_some())
        (*native_text_input_)->operator()(None<TextInputRequest>());
    if (native_text_state_.is_some() && text_request_.is_some())
        (*native_text_state_)->operator()(None<TextInputState>());
}

auto EventRouter::disconnect(ConnectionId id) -> bool {
    for (auto &handler : handlers_)
        if (handler->id == id && handler->active) {
            handler.get()->active = false;
            routes_dirty_ = true;
            prune_requested_ = true;
            if (!busy_)
                handlers_.retain([](const auto &item) {
                    return item->active;
                });
            document_.bindings().wake();
            return true;
        }
    return false;
}

auto EventRouter::clear_native_text_input() -> Result<empty, InputError> {
    if (busy_ || !document_.can_route())
        return Err(InputError::Reentrant);
    if (native_text_input_.is_some())
        (*native_text_input_)->operator()(None<TextInputRequest>());
    if (native_text_state_.is_some())
        (*native_text_state_)->operator()(None<TextInputState>());
    native_text_input_ = None();
    native_text_state_ = None();
    delivered_text_state_ = None();
    text_result_ = NativeTextInputResult::Unsupported;
    return Ok(empty {});
}

auto EventRouter::text_client_changed(UiId client) -> Result<empty, InputError> {
    const auto *entry = text_client_entry(client);
    if (entry && !entry->secure && !entry->surrounding.present())
        text_clients_.retain([&](const auto &value) {
            return value.client != client;
        });
    if (!busy_ && document_.can_route()) {
        begin();
        return end();
    }
    document_.bindings().wake();
    return Ok(empty {});
}

auto EventRouter::set_text_input_secure(UiId client, bool secure) -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (!document_.valid(client))
        return Err(InputError::InvalidId);
    if (auto *entry = text_client_entry(client)) {
        if (entry->secure == secure)
            return Ok(empty {});
        entry->secure = secure;
        entry->surrounding = {};
        entry->cause = TextChangeCause::Other;
        entry->composition = {};
        entry->resend = false;
    } else if (secure)
        text_clients_.push({ .client = client, .secure = true });
    else
        return Ok(empty {});
    return text_client_changed(client);
}

auto EventRouter::set_text_input_surrounding(UiId client, TextSurrounding surrounding, TextChangeCause cause,
                                             TextInputComposition composition, bool resend)
    -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (!document_.valid(client))
        return Err(InputError::InvalidId);
    if (!surrounding.valid() || !composition.valid() || (composition.present() && !surrounding.present()) ||
        unsigned(cause) > unsigned(TextChangeCause::Other))
        return Err(InputError::InvalidEvent);
    if (auto *entry = text_client_entry(client)) {
        if (entry->secure || (!resend && entry->surrounding == surrounding && entry->composition == composition))
            return Ok(empty {});
        entry->surrounding = rstd::move(surrounding);
        entry->cause = cause;
        entry->composition = rstd::move(composition);
        entry->resend |= resend;
    } else if (surrounding.present())
        text_clients_.push({ client, rstd::move(surrounding), cause, rstd::move(composition), false, resend });
    else
        return Ok(empty {});
    return text_client_changed(client);
}

auto EventRouter::clear_clipboard() -> Result<empty, InputError> {
    if (busy_ || !document_.can_route())
        return Err(InputError::Reentrant);
    clipboard_ = None();
    clipboard_pending_.clear();
    return Ok(empty {});
}

void EventRouter::prune_clipboard() {
    clipboard_pending_.retain([&](const ClipboardPending &request) {
        auto mount = document_.mount_state(request.target);
        return mount && mount->mounted && mount->generation == request.mount;
    });
}

auto EventRouter::clipboard_mount(UiId target, ClipboardScope scope) -> Result<Serial, ClipboardError> {
    if (closed_ || !window_focused_ || (scope == ClipboardScope::Focus && focus_ != Some(target)) ||
        !update_ || !input_current_mount(document_, *update_, target))
        return Err(ClipboardError::Unavailable);
    if (!clipboard_)
        return Err(ClipboardError::Unsupported);
    if (clipboard_pending_.len() >= usize(32))
        return Err(ClipboardError::Limit);
    return Ok(Serial(update_->get(target)->mount_generation));
}

auto EventRouter::request_control_action(UiId target, Serial mount, Serial action) -> Result<empty, InputError> {
    if (!action)
        return Err(InputError::InvalidEvent);
    return command({ .type = CommandType::ControlAction, .target = Some(target), .input = { .type = EventType::ControlAction, .activation = activation_, .control_action = action }, .registration = mount });
}

auto EventRouter::request_clipboard(UiId target, ClipboardRead read, ClipboardScope scope)
    -> Result<ClipboardRequest<ClipEntry>, ClipboardError> {
    auto mount = clipboard_mount(target, scope);
    if (!mount)
        return Err(mount.unwrap_err());
    auto id = new_session();
    auto result = (*clipboard_)->get_clip_entry(id, read);
    if (!result)
        return Err(result.unwrap_err());
    if (result->is_pending())
        clipboard_pending_.push({ id, target, scope == ClipboardScope::Focus ? Some(Serial(focus_revision_)) : None<Serial>(), *mount, false, read });
    else if (result->value().is<ClipFormat::Image>() &&
             (read != ClipboardRead::ImageOrText || !result->value().as<ClipFormat::Image>().valid()))
        return Err(ClipboardError::Failed);
    return Ok(ClipboardRequest<ClipEntry> { id, rstd::move(result).unwrap() });
}

auto EventRouter::request_clipboard_write(UiId target, Serial activation, ref<str> text, ClipboardScope scope)
    -> Result<ClipboardRequest<void>, ClipboardError> {
    auto mount = clipboard_mount(target, scope);
    if (!mount)
        return Err(mount.unwrap_err());
    auto id = new_session();
    auto result = (*clipboard_)->set_text(id, activation, text);
    if (!result)
        return Err(result.unwrap_err());
    if (result->is_pending()) {
        auto revision = scope == ClipboardScope::Focus ? Some(Serial(focus_revision_)) : None<Serial>();
        clipboard_pending_.push({ id, target, revision, *mount, true });
    }
    return Ok(ClipboardRequest<void> { id, rstd::move(result).unwrap() });
}

auto EventRouter::native_capture(Index id, DeviceId device) const -> NativeCaptureResult {
    for (const auto &pointer : pointers_)
        if (pointer.id == id && pointer.device == device)
            return pointer.native_capture;
    return NativeCaptureResult::Unsupported;
}

auto EventRouter::pass_wheel_through(UiId target) -> Result<Binding, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || document_.routing())
        return Err(InputError::Reentrant);
    if (!document_.valid(target))
        return Err(InputError::InvalidId);
    wheel_pass_through_.retain([](const auto &entry) {
        return entry.guard.alive();
    });
    if (wheel_pass_through_.len() >= usize(65536))
        return Err(InputError::Limit);
    auto binding = document_.bindings().make();
    wheel_pass_through_.push({ target, binding.guard() });
    return Ok(rstd::move(binding));
}

auto EventRouter::hit_self(const UiVisual &node, Point local, bool ordinary) -> bool {
    if (!node.modifier_hit || node.modifier_hit->regions.is_empty())
        return ordinary;
    const auto &geometry = *node.modifier_hit.get();
    bool has_positioned_input {};
    for (const auto &region : geometry.regions)
        has_positioned_input |= region.accepts_input;
    if (!has_positioned_input)
        return ordinary;
    const auto row = node_routes(node.id);
    if (!row)
        return false;
    for (auto index : row->behaviors) {
        const auto &entry = *behaviors_[index];
        if (entry.target != node.id || (entry.binding && !entry.binding->alive()))
            continue;
        if (!entry.input_position) {
            if (ordinary)
                return true;
            continue;
        }
        const auto *region = geometry.find(entry.role);
        if (region && geometry.contains(*region, local))
            return true;
    }
    if (ordinary)
        for (auto index : row->handlers) {
            const auto &entry = *handlers_[index].get();
            if (entry.target == node.id && entry.active && (!entry.binding || entry.binding->alive()))
                return true;
        }
    return false;
}

auto EventRouter::hit_at(const InputSnapshot &snapshot, Point position, bool wheel) -> Option<UiId> {
    auto include = [&](UiId node) {
        if (wheel)
            for (const auto &entry : wheel_pass_through_)
                if (entry.target == node && entry.guard.alive())
                    return false;
        return true;
    };
    empty ignore;
    auto target = HitTest::target_at_observing(snapshot, position, include, ignore, [this](const UiVisual &node, Point local, bool ordinary) {
        return hit_self(node, local, ordinary);
    });
    return target.is_some() && scopes_.allows(snapshot, *target, true) ? target : None<UiId>();
}

auto EventRouter::pointer_available(UiId id) const -> bool {
    if (closed_ || !window_focused_ || update_.is_none() || !eligible(*update_, id, true))
        return false;
    auto mount = document_.mount_state(id);
    auto visual = update_->get(id);
    if (mount.is_err() || !mount->mounted || !visual || visual->mount_generation != mount->generation)
        return false;
    auto cursor = Some(id);
    while (cursor) {
        auto style = document_.resolved_style(*cursor);
        if (style.is_err() || !style->visible || !style->enabled || !style->hit_test_visible ||
            !style->transform.is_invertible())
            return false;
        auto relation = document_.parent_relation(*cursor);
        if (relation.is_err())
            return false;
        if (relation->is_none())
            return cursor == update_->root();
        cursor = Some(UiId((**relation).parent));
    }
    return false;
}

auto EventRouter::input_availability(UiId id) -> InputAvailability {
    auto mount = document_.mount_state(id);
    if (mount.is_err())
        return {};
    InputAvailability result { mount->mounted, true, true, window_focused_, pointer_available(id), mount->generation };
    auto cursor = Some(id);
    while (cursor) {
        auto style = document_.resolved_style(*cursor);
        if (style.is_err())
            return {};
        result.visible &= style->visible;
        result.enabled &= style->enabled;
        auto relation = document_.parent_relation(*cursor);
        if (relation.is_err())
            return {};
        if (relation->is_none())
            return result;
        cursor = Some(UiId((**relation).parent));
    }
    return {};
}

auto EventRouter::focus_candidates() const -> Vec<UiId> {
    Vec<UiId> candidates;
    if (update_.is_some())
        for (const auto &visual : update_->visuals())
            if (focus_eligible(*update_, visual.id))
                candidates.push(UiId(visual.id));
    return candidates;
}

auto EventRouter::focus_accepted(UiId id) -> bool {
    for (auto &provider : focus_providers_.as_mut_slice().as_mut_ref()) {
        if (!provider.guard.alive() || !input_descendant(*update_, provider.root, id))
            continue;
        if (!(*provider.accepts)(*update_, id))
            return false;
    }
    return true;
}

auto EventRouter::spatial_focus_neighbor(FocusDirection direction) -> Option<UiId> {
    const auto root = scopes_.focus_root() ? scopes_.focus_root() : update_->root();
    if (!root)
        return None();
    const auto origin = focus_ ? *focus_ : *root;
    auto source = focus_bounds(*update_, origin, direction, focus_area(origin));
    if (!source)
        return None();
    const bool horizontal = direction == FocusDirection::Left || direction == FocusDirection::Right;
    if (!focus_) {
        const bool backwards = direction == FocusDirection::Left || direction == FocusDirection::Up;
        source->far = source->near;
        const auto cross = backwards ? source->cross_end : source->cross_start;
        source->cross_start = source->cross_end = cross;
    }
    auto in_region = [&](auto &self, UiId region, Option<UiId> skip) -> Option<UiId> {
        Option<UiId> best;
        FocusBounds bounds {};
        const auto collect = [&](auto &walk, UiId id) -> void {
            const auto *node = update_->get(id);
            if (!node || skip == Some(UiId(id)) || !node->enabled || !node->properties.visible)
                return;
            if (id != region && focus_branch(id)) {
                const auto next = focus_bounds(*update_, id, direction, focus_area(id));
                if (!next || !directional_candidate(*source, *next))
                    return;
                if (best && !beam_wins(*source, *next, bounds, horizontal) &&
                    (beam_wins(*source, bounds, *next, horizontal) ||
                     directional_score(*source, *next) >= directional_score(*source, bounds)))
                    return;
                const auto candidate = focus_eligible(*update_, id) && focus_accepted(id) ? Some(UiId(id))
                                                                                          : self(self, id, {});
                if (candidate) {
                    best = candidate;
                    bounds = *next;
                }
                return;
            }
            for (const auto child : node->children)
                walk(walk, child);
        };
        collect(collect, region);
        return best;
    };
    if (focus_) {
        auto skip = focus_;
        const auto *active = update_->get(*focus_);
        auto parent = active ? active->parent : None<UiId>();
        while (parent) {
            if (*parent == *root || focus_branch(*parent)) {
                if (auto next = in_region(in_region, *parent, skip))
                    return next;
                skip = parent;
                if (*parent == *root)
                    return None();
            }
            const auto *node = update_->get(*parent);
            parent = node ? node->parent : None<UiId>();
        }
        return None();
    }
    return in_region(in_region, *root, {});
}

auto EventRouter::focus_group_descendant(UiId root, FocusDirection direction) -> Option<UiId> {
    Option<UiId> first, last;
    for (const auto &visual : update_->visuals()) {
        if (visual.id == root || !input_descendant(*update_, root, visual.id) || !focus_eligible(*update_, visual.id) ||
            !focus_accepted(visual.id))
            continue;
        if (direction == FocusDirection::Next)
            return Some(UiId(visual.id));
        if (!first)
            first = Some(UiId(visual.id));
        last = Some(UiId(visual.id));
    }
    if (!first || first == last || direction == FocusDirection::Previous)
        return direction == FocusDirection::Previous ? last : first;
    if (direction == FocusDirection::Enter || direction == FocusDirection::Exit) {
        const auto policy = focus_policy(root);
        direction = policy && policy->properties.right_to_left ? FocusDirection::Left : FocusDirection::Right;
    }
    auto source = focus_bounds(*update_, root, direction, focus_area(root));
    if (!source)
        return first;
    source->far = source->near;
    const bool backwards = direction == FocusDirection::Left || direction == FocusDirection::Up;
    source->cross_start = source->cross_end = backwards ? source->cross_end : source->cross_start;
    Option<UiId> best;
    Scalar score {};
    for (const auto &visual : update_->visuals()) {
        if (visual.id == root || !input_descendant(*update_, root, visual.id) || !focus_eligible(*update_, visual.id) ||
            !focus_accepted(visual.id))
            continue;
        const auto bounds = focus_bounds(*update_, visual.id, direction, focus_area(visual.id));
        if (!bounds || !directional_candidate(*source, *bounds))
            continue;
        const auto next = directional_score(*source, *bounds);
        if (!best || next < score) {
            best = Some(UiId(visual.id));
            score = next;
        }
    }
    return best ? best : first;
}

auto EventRouter::focus_neighbor(FocusDirection direction, bool wrap, Option<UiId> within) -> Option<UiId> {
    if (!update_)
        return None();
    if (spatial(direction))
        return spatial_focus_neighbor(direction);
    if (direction == FocusDirection::Enter || direction == FocusDirection::Exit) {
        if (!focus_)
            return None();
        if (direction == FocusDirection::Enter)
            return focus_group_descendant(*focus_, direction);
        auto cursor = update_->get(*focus_)->parent;
        while (cursor && cursor != update_->root()) {
            if (focus_eligible(*update_, *cursor) && focus_accepted(*cursor))
                return cursor;
            cursor = update_->get(*cursor)->parent;
        }
        return None();
    }
    const bool backwards = direction == FocusDirection::Previous;
    Option<UiId> tab_group;
    if (!within && focus_) {
        for (auto id = update_->get(*focus_)->parent; id; id = update_->get(*id)->parent) {
            const auto *policy = focus_policy(*id);
            if (policy && policy->properties.single_tab_stop) {
                tab_group = id;
                break;
            }
        }
    }
    Option<UiId> first, last;
    bool found {};
    for (const auto &visual : update_->visuals()) {
        const auto id = visual.id;
        if ((within && (id == *within || !input_descendant(*update_, *within, id))) || !focus_eligible(*update_, id))
            continue;
        if (focus_ == Some(id)) {
            found = true;
            if (backwards && last)
                return last;
            continue;
        }
        if ((tab_group && input_descendant(*update_, *tab_group, id)) || !focus_accepted(id))
            continue;
        if (found && !backwards)
            return Some(UiId(id));
        if (!first)
            first = Some(UiId(id));
        last = Some(UiId(id));
    }
    if (!found || wrap) {
        auto target = backwards ? last : first;
        return target ? target : within ? None<UiId>()
                                        : focus_;
    }
    return None();
}

auto EventRouter::focus_provider(UiId root) -> FocusSearchProvider * {
    for (auto &provider : focus_providers_.as_mut_slice().as_mut_ref())
        if (provider.root == root && provider.guard.alive())
            return &provider;
    return nullptr;
}

auto EventRouter::enclosing_focus_provider(UiId origin, Option<UiId> neighbor, Option<UiId> after)
    -> FocusSearchProvider * {
    auto route = path(*update_, origin);
    for (auto i = route.len(); i > usize();) {
        const auto id = route[--i];
        if (after) {
            if (*after == id)
                after = None();
            continue;
        }
        if (neighbor && id != *neighbor && input_descendant(*update_, id, *neighbor))
            break;
        if (auto provider = focus_provider(id))
            return provider;
    }
    return nullptr;
}

auto EventRouter::release_focus_search() -> bool {
    if (!focus_search_)
        return false;
    const auto root = focus_search_->root;
    focus_search_ = None();
    auto provider = focus_provider(root);
    return provider && (*provider->release)();
}

auto EventRouter::move_focus(bool backwards) -> Result<empty, InputError> {
    return move_focus(backwards ? FocusDirection::Previous : FocusDirection::Next);
}

auto EventRouter::move_focus_within(UiId root, FocusStep step) -> Result<empty, InputError> {
    if (closed_ || !controls_ || !window_focused_ || !update_)
        return Err(InputError::Unavailable);
    if (resolving_focus_ || (!busy_ && !document_.can_route()))
        return Err(InputError::Reentrant);
    if (!update_->get(root))
        return Err(InputError::InvalidId);
    if (unsigned(step) > unsigned(FocusStep::Last))
        return Err(InputError::InvalidEvent);
    release_focus_search();
    if (focus_captured_)
        return Ok(empty {});
    const auto direction = step == FocusStep::Previous || step == FocusStep::Last
                               ? FocusDirection::Previous
                               : FocusDirection::Next;
    auto target = step == FocusStep::First || step == FocusStep::Last
                      ? focus_group_descendant(root, direction)
                      : focus_neighbor(direction, true, Some(root));
    return navigate_focus(target, direction);
}

auto EventRouter::navigate_focus(Option<UiId> target, FocusDirection direction) -> Result<empty, InputError> {
    if (!target)
        return Ok(empty {});
    auto link = tab_text_link(*target, direction == FocusDirection::Previous);
    if (focus_ == target && (!link || link == focused_text_link(*target)))
        return Ok(empty {});
    return command({ .type = CommandType::Focus, .target = target, .direction = direction, .focus_origin = FocusOrigin::Keyboard, .text_link = link });
}

auto EventRouter::move_focus(FocusDirection direction) -> Result<empty, InputError> {
    if (closed_ || !controls_ || !window_focused_ || !update_)
        return Err(InputError::Unavailable);
    if (resolving_focus_ || (!busy_ && !document_.can_route()))
        return Err(InputError::Reentrant);
    if (unsigned(direction) > unsigned(FocusDirection::Exit))
        return Err(InputError::InvalidEvent);
    release_focus_search();
    if (focus_captured_)
        return Ok(empty {});
    const auto custom = focus_order(direction);
    if (custom.kind == FocusDestination::Kind::Cancel)
        return Ok(empty {});
    if (custom.kind == FocusDestination::Kind::Target) {
        const auto target = focus_request_eligible(*update_, custom.target) ? Some(UiId(custom.target)) : None<UiId>();
        return navigate_focus(target, direction);
    }
    if (focus_ && (direction == FocusDirection::Next || direction == FocusDirection::Previous))
        if (auto current = focused_text_link(*focus_))
            if (auto link = tab_text_link(*focus_, direction == FocusDirection::Previous, current))
                return command({ .type = CommandType::Focus, .target = focus_, .direction = direction, .focus_origin = FocusOrigin::Keyboard, .text_link = link });
    const auto neighbor = focus_neighbor(direction, false);
    if (focus_ && direction != FocusDirection::Enter && direction != FocusDirection::Exit) {
        if (auto provider = enclosing_focus_provider(*focus_, neighbor)) {
            const auto *root = update_->get(provider->root);
            focus_search_ =
                Some(FocusSearch { *focus_, provider->root, focus_revision_, root->mount_generation, direction });
            document_.bindings().wake();
            return Ok(empty {});
        }
    }
    const auto target = neighbor ? neighbor : focus_neighbor(direction, true);
    return navigate_focus(target, direction);
}

auto EventRouter::continue_focus_search() -> Result<bool, InputError> {
    if (!focus_search_pending())
        return Ok(false);
    auto search = *focus_search_;
    auto provider = focus_provider(search.root);
    const auto *root = update_->get(search.root);
    if (!provider || !root || root->mount_generation != search.mount || focus_revision_ != search.revision ||
        focus_ != Some(search.origin) || !focus_eligible(*update_, search.origin) || focus_captured_ ||
        !input_descendant(*update_, search.root, search.origin))
        return Ok(release_focus_search());
    const auto neighbor = focus_neighbor(search.direction, false);
    if (neighbor && *neighbor != search.root && input_descendant(*update_, search.root, *neighbor)) {
        focus_search_->selected = true;
        auto focused = navigate_focus(neighbor, search.direction);
        if (focused.is_err())
            return Err(focused.unwrap_err());
        return Ok(true);
    }
    if (search.probes < 12 && (*provider->extend)(*update_, search.direction)) {
        ++focus_search_->probes;
        return Ok(true);
    }
    auto enclosing = enclosing_focus_provider(search.origin, neighbor, Some(search.root));
    const auto released = release_focus_search();
    if (enclosing && search.probes < 12) {
        search.root = enclosing->root;
        search.mount = update_->get(enclosing->root)->mount_generation;
        ++search.probes;
        focus_search_ = Some(search);
        return Ok(true);
    }
    const auto fallback = focus_neighbor(search.direction, true);
    if (!fallback || focus_ == fallback)
        return Ok(released);
    auto focused = navigate_focus(fallback, search.direction);
    if (focused.is_err())
        return Err(focused.unwrap_err());
    return Ok(true);
}

auto EventRouter::transfer_input(ParticipantId participant, slice<PointerKey> pointers) -> Result<empty, InputError> {
    if (closed_ || update_.is_none())
        return Err(InputError::Unavailable);
    if (!busy_ && !document_.can_route())
        return Err(InputError::Reentrant);
    if (transfers_.len() >= usize(256))
        return Err(InputError::Limit);
    Transfer transfer { participant, {} };
    for (auto key : pointers) {
        auto state = pointer(key.pointer, key.device);
        if (!state || (!state->buttons && !state->contact))
            return Err(InputError::InvalidSequence);
        transfer.pointers.push(PointerKey(key));
    }
    transfers_.push(rstd::move(transfer));
    if (!busy_) {
        begin();
        return end();
    }
    return Ok(empty {});
}

auto EventRouter::release_input(slice<PointerKey> pointers) -> Result<empty, InputError> {
    if (closed_ || update_.is_none())
        return Err(InputError::Unavailable);
    if (!busy_ && !document_.can_route())
        return Err(InputError::Reentrant);
    if (releases_.len() >= usize(256))
        return Err(InputError::Limit);
    if (pointers.is_empty())
        return Err(InputError::InvalidSequence);
    Vec<PointerKey> pending;
    for (usize i {}; i < pointers.len(); ++i) {
        auto state = pointer(pointers[i].pointer, pointers[i].device);
        if (!state || (!state->buttons && !state->contact) || !arena_.has_stream(pointers[i]))
            return Err(InputError::InvalidSequence);
        for (usize j {}; j < i; ++j)
            if (pointers[i] == pointers[j])
                return Err(InputError::InvalidSequence);
        pending.push(PointerKey(pointers[i]));
    }
    releases_.push(rstd::move(pending));
    if (!busy_) {
        begin();
        return end();
    }
    return Ok(empty {});
}

auto EventRouter::cancel_subtree(UiId root) -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (!document_.valid(root))
        return Err(InputError::InvalidId);
    if (!update_ || !update_->get(root))
        return Ok(empty {});
    return command({ CommandType::CancelSubtree, 0, Some(root) });
}

auto EventRouter::cancel_detached() -> Result<empty, InputError> {
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || !document_.can_route())
        return Err(InputError::Reentrant);
    if (update_.is_none())
        return Ok(empty {});
    index_routes();
    begin();
    prune_clipboard();
    auto cancelled = arena_.cancel_detached(*update_, contacts_.as_slice());
    if (cancelled.is_err())
        failure_ = Some(cancelled.unwrap_err());
    auto detached = [&](UiId id) {
        return !input_current_mount(document_, *update_, id);
    };
    for (auto &pointer : pointers_) {
        const bool lost_capture = !refresh_arena_capture(pointer) || (pointer.capture && detached(*pointer.capture));
        auto lost_sequence =
            pointer.capture.is_none() && pointer.sequence_target.is_some() && detached(*pointer.sequence_target);
        auto lost_hover = pointer.hover.is_some() && detached(*pointer.hover);
        if (pointer.passive_hover && detached(pointer.passive_hover->node)) {
            passive_hover(pointer, None());
            pointer.hit_pending = true;
        }
        if (lost_capture || lost_sequence || (pointer.capture.is_none() && lost_hover))
            cancel(pointer, CancelReason::Detached);
        prune_hover(pointer, nullptr);
    }
    if (focus_.is_some() && detached(*focus_))
        change_focus(None(), CancelReason::Detached);
    if (text_client_.is_some() && detached(*text_client_))
        cancel_text_input(CancelReason::Detached);
    synchronize_availability(nullptr);
    return end();
}

auto EventRouter::captured(Index id, DeviceId device) const -> Option<UiId> {
    for (const auto &state : pointers_)
        if (state.id == id && state.device == device)
            return state.capture;
    return None();
}

auto EventRouter::maintenance_pending() const -> bool {
    return prune_requested_ || destruction_revision_ != document_.destruction_revision_ ||
           route_disconnect_revision_ != document_.bindings().disconnect_revision() || !commands_.is_empty() ||
           scopes_.pending() || expired_receivers();
}

auto EventRouter::pending_sync() const -> bool {
    return maintenance_pending() || hover_pending();
}

auto EventRouter::synchronize(InputSnapshot update) -> Result<empty, InputError> {
    return synchronize_snapshot(rstd::move(update), false);
}

auto EventRouter::synchronize_snapshot(InputSnapshot update, bool defer_hover) -> Result<empty, InputError> {
    auto probes = document_.active_work_probes_;
    auto work = UiWorkProbes::span(probes, UiWork::Synchronize);
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || !document_.can_route())
        return Err(InputError::Reentrant);
    if (update.document() != document_.session() || (update_.is_some() && update.revision() < update_->revision()))
        return Err(InputError::InvalidId);
    const bool topology_changed = !update_ || update_->topology_revision() != update.topology_revision();
    const bool hit_changed = !update_ || update_->hit_revision() != update.hit_revision();
    if (probes) {
        auto &counts = probes->counts(UiWork::Synchronize);
        ++counts.checked;
        counts.changed += !update_ || update_->revision() != update.revision();
    }
    const auto disconnected = document_.bindings().disconnect_revision();
    const bool hover_observers_changed = !passive_hover_observers_.is_empty() &&
                                         (route_disconnect_revision_ != disconnected ||
                                          destruction_revision_ != document_.destruction_revision_);
    if (hover_observers_changed)
        passive_hover_observers_.retain([&](const auto &entry) {
            return entry.guard.alive() && document_.valid(entry.target.node);
        });
    const bool destroyed = destruction_revision_ != document_.destruction_revision_;
    destruction_revision_ = document_.destruction_revision_;
    prune_requested_ |= destroyed || route_disconnect_revision_ != disconnected || expired_receivers();
    route_disconnect_revision_ = disconnected;
    begin();
    controls_ = false;
    auto can_focus = [&](const InputSnapshot &snapshot, UiId id) {
        return focus_eligible(snapshot, id);
    };
    auto previous_scope = scopes_.pointer_root();
    const auto previous_focus_scope = scopes_.focus_scope();
    auto restore = scopes_.synchronize(update, can_focus);
    arena_.set_scope_root(scopes_.pointer_root());
    if (update_.is_some()) {
        auto synchronized = arena_.synchronize(*update_, update, contacts_.as_slice());
        if (synchronized.is_err()) {
            failure_ = Some(synchronized.unwrap_err());
            return end();
        }
        for (auto &state : pointers_) {
            const bool lost_registration = !capture_registration_alive(state);
            const bool lost_arena_owner = !refresh_arena_capture(state);
            bool lost_capture = state.capture && (!same_mount(update, *state.capture, true) || lost_registration || lost_arena_owner);
            bool lost_hover = state.hover.is_some() && !same_mount(update, *state.hover, true);
            if (state.passive_hover && !same_mount(update, state.passive_hover->node, true))
                passive_hover(state, None());
            bool lost_sequence = state.capture.is_none() && state.sequence_target.is_some() &&
                                 !same_mount(update, *state.sequence_target, true);
            if (lost_capture || lost_sequence || (state.capture.is_none() && lost_hover)) {
                bool outside =
                    (state.capture.is_some() && !scopes_.allows(update, *state.capture, true)) ||
                    (state.sequence_target.is_some() && !scopes_.allows(update, *state.sequence_target, true));
                cancel(state, outside ? CancelReason::ScopeChanged : lost_registration ? CancelReason::ReceiverLost
                                                                                       : CancelReason::Detached);
            }
            if (lost_hover || (!state.hover && !state.hover_path.is_empty()))
                prune_hover(state, &update);
        }
        if (focus_.is_some() && !same_mount(update, *focus_, false))
            change_focus(None());
    }
    pointers_.retain([](const Pointer &pointer) {
        return pointer.kind != PointerKind::Touch || pointer.contact || pointer.capture.is_some();
    });
    refresh_contacts();
    if (prune_requested_)
        arena_.prune();
    const bool scope_changed = previous_scope != scopes_.pointer_root();
    availability_dirty_ |= scope_changed;
    synchronize_availability(&update);
    if (topology_changed && !focus_dirty_ && update_ && !focus_observers_.is_empty()) {
        auto cursor = focus_;
        while (cursor) {
            const auto *before = update_->get(*cursor), *after = update.get(*cursor);
            if (!before || !after || before->parent != after->parent) {
                focus_dirty_ = true;
                break;
            }
            cursor = before->parent;
        }
    }
    update_ = Some(rstd::move(update));
    if (topology_changed)
        prune_clipboard();
    if (focus_ && text_link_focus_ && !focused_text_link(*focus_))
        change_focus(None());
    controls_ = true;
    if (window_focused_) {
        if (restore.is_some()) {
            change_focus(scopes_.restore_target(*update_, *restore, can_focus), CancelReason::FocusLost, FocusOrigin::Restored, {}, FocusReveal::PreserveScroll);
        } else if (focus_ && previous_focus_scope != scopes_.focus_scope())
            scopes_.remember_focus(*update_, *focus_);
    }
    scopes_.resolve_focus(*update_, window_focused_, [&](UiId target, Option<UiId> scope, FocusRequestTarget kind) -> Result<empty, InputError> {
        if (kind == FocusRequestTarget::FirstDescendant) {
            auto first = focus_group_descendant(target, FocusDirection::Next);
            if (!first)
                return Err(InputError::FocusCancelled);
            target = *first;
        }
        return apply_focus_request(Some(target), FocusDirection::Enter, false, scope);
    });
    if (window_focused_)
        for (auto &state : pointers_) {
            state.hover_dirty |= topology_changed;
            state.hit_pending |= hit_changed || scope_changed || state.hover_dirty || hover_observers_changed;
            if (!defer_hover)
                update_hover(state);
        }
    return end();
}

auto EventRouter::can_coalesce(const InputEvent &a, const InputEvent &b) -> bool {
    if (a.type != EventType::PointerMove || b.type != a.type || a.pointer != b.pointer || a.device != b.device ||
        a.pointer_kind != b.pointer_kind || a.coordinate_generation != b.coordinate_generation ||
        a.sample_time.clock != b.sample_time.clock || b.sample_time.nanoseconds < a.sample_time.nanoseconds ||
        a.modifiers.shift != b.modifiers.shift || a.modifiers.control != b.modifiers.control ||
        a.modifiers.alt != b.modifiers.alt || a.modifiers.meta != b.modifiers.meta || arena_.has_participants())
        return false;
    auto state = pointer(a.pointer, a.device);
    if (!state || state->capture.is_none() || (!state->buttons && !state->contact))
        return false;
    if (busy_)
        return false;
    auto row = node_routes(*state->capture);
    if (!row || every_sample_ != usize() || motion_handlers_ != usize())
        return false;
    for (auto index : row->behaviors) {
        const auto &entry = behaviors_[index];
        if (entry->target == *state->capture && (entry->binding.is_none() || entry->binding->alive()))
            return true;
    }
    return false;
}

auto EventRouter::completed_node(UiId id) const -> bool {
    auto current = update_ ? update_->get(id) : nullptr;
    auto completed = completed_frame_ ? completed_frame_->update().get(id) : nullptr;
    return current && completed && current->mount_generation == completed->mount_generation;
}

auto EventRouter::completed_content(UiId id, Serial source_id) const -> Result<Option<FrameContent>, FrameError> {
    if (!completed_node(id))
        return Ok(None<FrameContent>());
    return completed_frame_->content(id, source_id);
}

auto EventRouter::completed_image(UiId id, Serial image_id) const -> Result<Option<FrameImage>, FrameError> {
    if (!completed_node(id))
        return Ok(None<FrameImage>());
    return completed_frame_->image(id, image_id);
}

auto EventRouter::allows_semantics(const InputSnapshot &snapshot, UiId target) const -> bool {
    // A scope that contains focus can be used by a non-modal control, such as a menu.
    return !closed_ && scopes_.allows(snapshot, target, true);
}

auto EventRouter::dispatch_semantics(UiId target, SemanticsAction action, Option<SemanticsPosition> position,
                                     Option<Serial> text_link) -> Result<bool, InputError> {
    if (busy_ || !document_.can_route())
        return Err(InputError::Reentrant);
    if (closed_ || !controls_ || !window_focused_ || update_.is_none())
        return Err(InputError::Unavailable);
    bool focus = action == SemanticsAction::Focus;
    if (!allows_semantics(*update_, target) ||
        !(focus ? focus_eligible(*update_, target) : input_eligible(*update_, target, false, false)))
        return Ok(false);
    if (focus) {
        auto result = command({ .type = CommandType::Focus, .target = Some(target), .report_focus_refusal = true, .text_link = text_link });
        if (result.is_err()) {
            const auto error = result.unwrap_err();
            if (error == InputError::FocusCaptured || error == InputError::FocusCancelled)
                return Ok(false);
            return Err(error);
        }
        return Ok(focus_ == Some(target) && (!text_link || focused_text_link(target) == text_link));
    }
    begin();
    InputEvent input { .type = EventType::SemanticAction,
                       .semantic_action = action,
                       .semantic_position = position,
                       .semantic_text_link = text_link };
    auto handled = route(*update_, target, input, true);
    if (!handled && text_link && action == SemanticsAction::Activate)
        handled = activate_text_link(target, *text_link);
    auto result = end();
    if (result.is_err())
        return Err(result.unwrap_err());
    return Ok(handled);
}

auto EventRouter::platform_back_available(const PlatformBackTarget &target) const -> bool {
    return target.guard.alive() && update_ && input_current_mount(document_, *update_, target.node) &&
           eligible(*update_, target.node, false, false);
}

auto EventRouter::can_handle_platform_back() const -> bool {
    if (closed_)
        return false;
    if (platform_back_active_)
        return true;
    for (const auto &target : platform_back_targets_)
        if (platform_back_available(target))
            return true;
    return false;
}

auto EventRouter::platform_back(PlatformBackGesture gesture) -> bool {
    if (closed_ || busy_ || delivering_platform_back_ || !document_.can_route() || !finite(gesture.progress) ||
        gesture.progress < 0 || gesture.progress > 1 || unsigned(gesture.phase) > unsigned(PlatformBackPhase::Commit))
        return false;
    if (!platform_back_active_ && gesture.phase == PlatformBackPhase::Commit)
        (void)platform_back({ PlatformBackPhase::Begin });
    delivering_platform_back_ = true;
    struct Reset {
        bool &active;
        ~Reset() { active = false; }
    } reset { delivering_platform_back_ };
    if (gesture.phase == PlatformBackPhase::Begin) {
        if (platform_back_active_)
            return true;
        for (auto index = platform_back_targets_.len(); index > usize();) {
            const auto &target = platform_back_targets_[--index];
            if (!platform_back_available(target))
                continue;
            const auto mount = update_->get(target.node)->mount_generation;
            auto callback = target.callback.clone();
            if ((*callback.get())->operator()(gesture)) {
                platform_back_active_ = Some(PlatformBackTarget { target.node, target.guard, rstd::move(callback) });
                platform_back_mount_ = mount;
                platform_back_invalidated_ = false;
                return true;
            }
        }
        return false;
    }
    if (!platform_back_active_)
        return false;
    const auto &active = *platform_back_active_;
    const PlatformBackTarget target { active.node, active.guard, active.callback.clone() };
    if (gesture.phase == PlatformBackPhase::Cancel || gesture.phase == PlatformBackPhase::Commit)
        platform_back_active_ = None();
    const bool mounted = target.guard.alive() && update_ && input_current_mount(document_, *update_, target.node) &&
                         update_->get(target.node)->mount_generation == platform_back_mount_;
    if (mounted && !platform_back_invalidated_) {
        if (!eligible(*update_, target.node, false, false)) {
            platform_back_invalidated_ = true;
            gesture = { PlatformBackPhase::Cancel };
        }
        auto callback = target.callback.clone();
        (void)(*callback.get())->operator()(gesture);
    }
    return true;
}

auto EventRouter::dispatch(InputEvent input) -> Result<empty, InputError> {
    work_ = {};
    if (closed_)
        return Err(InputError::Unavailable);
    if (busy_ || !document_.can_route())
        return Err(InputError::Reentrant);
    if (update_.is_none())
        return Err(InputError::Unavailable);
    bool pointer_enter = input.type == EventType::WindowPointerEnter;
    bool pointer_leave = input.type == EventType::WindowPointerLeave;
    bool pointer_event = pointer_enter || input.type == EventType::PointerMove ||
                         input.type == EventType::PointerDown || input.type == EventType::PointerUp ||
                         input.type == EventType::PointerCancel;
    bool key_event = input.type == EventType::KeyDown || input.type == EventType::KeyUp;
    bool text_key = key_event && input.text_session;
    bool transaction_event = input.type == EventType::TextTransaction;
    bool clipboard_event = input.type == EventType::ClipboardResult;
    bool clipboard_write_event = input.type == EventType::ClipboardWriteResult;
    bool text_event = input.type == EventType::TextInput || input.type == EventType::TextEditing || transaction_event;
    bool wheel_event = input.type == EventType::Wheel;
    bool device_event = input.type == EventType::DeviceLost;
    bool reset_event = input.type == EventType::InputReset;
    bool window_event = input.type == EventType::WindowFocusLost || input.type == EventType::WindowFocusGained;
    if (input.control_action || input.semantic_text_link ||
        (!pointer_event && !pointer_leave && !key_event && !text_event && !clipboard_event && !clipboard_write_event &&
         !window_event && !wheel_event && !device_event && !reset_event) ||
        (text_event && !transaction_event &&
         (!input.text.present() || (input.type == EventType::TextInput && input.text.selection().is_some()))) ||
        (transaction_event && (!input.transaction.get() || input.text.present())) ||
        (!transaction_event && input.transaction.get()) ||
        (input.clipboard_image.present() && (!clipboard_event || !input.clipboard_image.valid())) ||
        (clipboard_event &&
         (!input.clipboard_request || input.text_session ||
          unsigned(input.clipboard_error.is_some()) + unsigned(input.text.present()) + unsigned(input.clipboard_image.present()) != 1 ||
          input.text.selection().is_some() ||
          (input.clipboard_error.is_some() && unsigned(*input.clipboard_error) > unsigned(ClipboardError::Limit)))) ||
        (clipboard_write_event &&
         (!input.clipboard_request || input.text.present() || input.text_session ||
          (input.clipboard_error.is_some() && unsigned(*input.clipboard_error) > unsigned(ClipboardError::Limit)))) ||
        (!clipboard_event && !clipboard_write_event && (input.clipboard_request || input.clipboard_error.is_some())) ||
        (!text_event && !clipboard_event && input.text.present()) ||
        (!key_event && !text_event && input.text_session) ||
        ((pointer_event || wheel_event) && (!finite(input.position.x) || !finite(input.position.y))) ||
        (wheel_event && (!finite(input.scroll_delta.x) || !finite(input.scroll_delta.y) ||
                         static_cast<unsigned>(input.scroll_unit) > static_cast<unsigned>(ScrollUnit::Lines))))
        return Err(InputError::InvalidEvent);
    if (!window_focused_ && !window_event && !reset_event)
        return Ok(empty {});
    if (static_cast<unsigned>(input.button) > static_cast<unsigned>(PointerButton::Forward) ||
        static_cast<unsigned>(input.pointer_kind) > static_cast<unsigned>(PointerKind::Touch))
        return Err(InputError::InvalidEvent);
    unsigned mask = input.button == PointerButton::None ? 0u : 1u << (static_cast<unsigned>(input.button) - 1);
    if ((input.type == EventType::PointerDown || input.type == EventType::PointerUp) && !mask &&
        input.pointer_kind != PointerKind::Touch)
        return Err(InputError::InvalidEvent);
    Pointer *state {};
    if (pointer_event) {
        state = pointer(input.pointer, input.device);
        if (!state) {
            if (input.type == EventType::PointerUp)
                return Ok(empty {});
            if (input.type == EventType::PointerCancel)
                return Ok(empty {});
            if (pointers_.len() >= usize(32))
                return Err(InputError::Limit);
            pointers_.push({ input.pointer, input.position, input.pointer_kind, 0, {}, {}, {}, input.device });
            state = pointer(input.pointer, input.device);
        }
        if (input.type == EventType::PointerDown &&
            ((state->buttons & mask) || (state->kind == PointerKind::Touch && state->contact)))
            return Err(InputError::InvalidSequence);
        if (input.type == EventType::PointerUp && !(state->buttons & mask) &&
            !(state->kind == PointerKind::Touch && state->contact))
            return Ok(empty {});
        if (state->kind == PointerKind::Mouse)
            cursor_pointer_ = Some(PointerKey { state->device, state->id });
        if (pointer_enter) {
            state->inside_window = true;
            state->hit_pending = true;
            input.type = EventType::PointerMove;
        }
    }
    begin();
    activation_ = input.activation;
    if (input.type == EventType::KeyDown && !text_key)
        update_input_mode(InputMode::Keyboard);
    else if (input.type == EventType::PointerDown)
        update_input_mode(input.pointer_kind == PointerKind::Touch ? InputMode::Touch : InputMode::Keyboard);
    if (pointer_leave) {
        auto value = pointer(input.pointer, input.device);
        if (value) {
            value->inside_window = false;
            clear_hover(*value);
        }
    } else if (reset_event) {
        clipboard_pending_.clear();
        availability_dirty_ = true;
        controls_ = false;
        scopes_.forget_focus();
        for (auto &value : pointers_) {
            cancel(value, CancelReason::InputLost);
            clear_hover(value);
        }
        pointers_.clear();
        change_focus(None(), CancelReason::InputLost);
        if (input.window_focused.is_some())
            window_focused_ = *input.window_focused;
        controls_ = true;
    } else if (input.type == EventType::WindowFocusLost) {
        availability_dirty_ = true;
        controls_ = false;
        window_focused_ = false;
        clipboard_pending_.clear();
        scopes_.forget_focus();
        for (auto &value : pointers_) {
            cancel(value, CancelReason::FocusLost);
            clear_hover(value);
        }
        pointers_.clear();
        change_focus(None());
        controls_ = true;
    } else if (input.type == EventType::WindowFocusGained) {
        availability_dirty_ = true;
        window_focused_ = true;
        refresh_text_input(true);
    } else if (device_event) {
        controls_ = false;
        for (auto &value : pointers_)
            if (value.device == input.device) {
                cancel(value, CancelReason::DeviceLost);
                clear_hover(value);
            }
        pointers_.retain([&](const Pointer &value) {
            return value.device != input.device;
        });
        controls_ = true;
    } else if (wheel_event) {
        auto hit = hit_at(*update_, input.position, true);
        if (hit.is_some())
            route(*update_, *hit, input);
    } else if (clipboard_event || clipboard_write_event) {
        Option<UiId> target;
        for (const auto &pending : clipboard_pending_) {
            if (pending.id != input.clipboard_request || pending.write != clipboard_write_event)
                continue;
            if (input.clipboard_image.present() && pending.read != ClipboardRead::ImageOrText)
                return Err(InputError::InvalidEvent);
            if ((!pending.focus_revision || (*pending.focus_revision == focus_revision_ && focus_ == Some(pending.target))) &&
                input_current_mount(document_, *update_, pending.target) &&
                update_->get(pending.target)->mount_generation == pending.mount)
                target = Some(UiId(pending.target));
            break;
        }
        clipboard_pending_.retain([&](const ClipboardPending &pending) {
            return pending.id != input.clipboard_request || pending.write != clipboard_write_event;
        });
        if (target)
            route(*update_, *target, input, true);
    } else if (text_event || text_key) {
        if (text_client_.is_some() && text_request_.is_some() &&
            (input.text_session == 0 || input.text_session == text_request_->session))
            route(*update_, *text_client_, input);
    } else if (key_event) {
        auto target = focus_.is_some() ? focus_ : scopes_.focus_root();
        const auto route_key = [&] {
            const auto existing_commands = commands_.len();
            if (target.is_some() && route(*update_, *target, input))
                return true;
            for (auto i = existing_commands; i < commands_.len(); ++i)
                if (commands_[i].type == CommandType::Focus)
                    return true;
            return false;
        };
        bool prevented = route_key();
        if (!prevented && input.type == EventType::KeyDown && !input.repeat)
            for (const auto &alias : key_press_aliases_.as_slice())
                if (input.key == alias.source && input.modifiers == alias.modifiers) {
                    if (input.key != alias.target || input.modifiers != Modifiers {}) {
                        input.key = alias.target;
                        input.modifiers = {};
                        prevented = route_key();
                    }
                    break;
                }
        if (!prevented) {
            if (navigation_)
                (*navigation_)->operator()(*this, input);
            else
                TabNavigation {}(*this, input);
        }
    } else {
        state->hit_pending |= state->position != input.position;
        state->position = input.position;
        state->sample_time = input.sample_time;
        if (input.type == EventType::PointerCancel) {
            controls_ = false;
            cancel(*state, input.cancel_reason == CancelReason::None ? CancelReason::Native : input.cancel_reason);
            clear_hover(*state);
            state->hit_pending = true;
            controls_ = true;
        } else {
            update_hover(*state);
            auto hit = state->kind != PointerKind::Touch ? state->hover : state->inside_window && input.type == EventType::PointerDown ? hit_at(*update_, input.position)
                                                                                                                                       : None<UiId>();
            bool starting = input.type == EventType::PointerDown && !state->buttons && !state->contact;
            retain_pointer_focus_ = false;
            if (starting) {
                if (next_sequence_ == ~Serial {}) {
                    failure_ = Some(InputError::Limit);
                    return end();
                }
                state->sequence = next_sequence_++;
                state->recipients.clear();
                state->sequence_target = hit.is_some() ? Some(UiId(*hit)) : None<UiId>();
                state->claimed = false;
                state->relinquished = hit.is_none() && scopes_.pointer_root().is_some();
            }
            if (input.type == EventType::PointerDown) {
                // A chord during an existing drag must never open a menu on release.
                state->context_click = starting && input.button == PointerButton::Secondary;
                if (state->kind == PointerKind::Touch)
                    state->contact = true;
                else
                    state->buttons |= mask;
            }
            input.sequence = state->sequence;
            refresh_contacts();
            if ((state->buttons || state->contact) && !state->relinquished &&
                (state->sequence_target.is_some() || arena_.has_global_participants())) {
                auto claims =
                    arena_.process({ input, state->sequence_target.is_some() ? *state->sequence_target : UiId {} },
                                   *update_,
                                   contacts_.as_slice());
                auto observed = arena_.work();
                work_.observations += observed.observations;
                work_.claims += observed.claims;
                if (claims.is_err()) {
                    failure_ = Some(claims.unwrap_err());
                    return end();
                }
                for (const auto &change : claims.unwrap()) {
                    if (starting) {
                        auto affected = pointer(change.pointer.pointer, change.pointer.device);
                        if (!affected)
                            continue;
                        if (change.additional) {
                            route(*update_, change.target, event(EventType::CaptureGained, *affected), true);
                            continue;
                        }
                        release(*affected, false);
                        affected->capture = Some(UiId(change.target));
                        affected->claimed = true;
                        capture_native(*affected, true);
                        route(*update_, change.target, event(EventType::CaptureGained, *affected), true);
                    } else
                        apply_transfer(change);
                }
            }
            owner_targets_.clear();
            if (state->claimed)
                arena_.owners({ state->device, state->id }, owner_targets_);
            auto &owners = owner_targets_;
            if (!owners.is_empty()) {
                sharing_ = owners.len() > usize(1);
                shared_targets_.clear();
                for (auto target : owners)
                    shared_targets_.push(UiId(target));
                for (auto target : owners)
                    route(*update_, target, input);
                sharing_ = false;
                shared_targets_.clear();
            } else if (!state->relinquished) {
                auto target = state->capture.is_some()                                ? state->capture
                              : (state->kind == PointerKind::Touch || state->buttons) ? state->sequence_target
                                                                                      : state->hover;
                if (target.is_some())
                    route(*update_, *target, input);
            } else if (starting && state->inside_window) {
                if (auto target = scopes_.outside_press_target())
                    route(*update_, *target, input, true);
            }
            drain();
            if (starting && !retain_pointer_focus_ && state->inside_window &&
                input.pointer_kind == PointerKind::Mouse && focus_ &&
                auto_clear_focus_ == AutoClearFocusBehavior::CursorBased &&
                cursor_outside_layout_bounds(*update_, focus_retention_boundary(*update_, *focus_), input.position))
                (void)apply_focus_request(None<UiId>(), FocusDirection::Exit, false);
            if (input.type == EventType::PointerUp) {
                state->buttons &= ~mask;
                if (state->kind == PointerKind::Touch)
                    state->contact = false;
                if (!state->buttons && !state->contact) {
                    controls_ = false;
                    release(*state);
                    controls_ = true;
                    arena_.end({ state->device, state->id }, *update_, contacts_.as_slice());
                    state->sequence_target = None();
                    state->claimed = false;
                    state->recipients.clear();
                }
            }
        }
        if (state->kind == PointerKind::Touch &&
            (input.type == EventType::PointerUp || input.type == EventType::PointerCancel)) {
            clear_hover(*state);
            pointers_.retain(
                [&](const Pointer &value) {
                    return value.id != input.pointer || value.device != input.device;
                });
        }
    }
    refresh_contacts();
    return end();
}

auto EventRouter::close() -> Result<empty, InputError> {
    if (closed_)
        return Ok(empty {});
    if (busy_ || !document_.can_route())
        return Err(InputError::Reentrant);
    (void)platform_back({ PlatformBackPhase::Cancel });
    for (auto &target : platform_back_targets_)
        target.guard.disconnect();
    platform_back_targets_.clear();
    if (update_.is_some()) {
        begin();
        controls_ = false;
        window_focused_ = false;
        availability_dirty_ = true;
        for (auto &pointer : pointers_) {
            cancel(pointer, CancelReason::Closed);
            clear_hover(pointer);
        }
        pointers_.clear();
        change_focus(None(), CancelReason::Closed);
        auto result = end();
        if (result.is_err())
            return result;
    }
    closed_ = true;
    release_focus_search();
    for (auto &provider : focus_providers_)
        provider.guard.disconnect();
    focus_providers_.clear();
    focus_policies_.clear();
    text_link_actions_.retain([](const auto &, const auto &entry) {
        entry.guard.disconnect();
        return false;
    });
    for (auto &observer : pointer_observers_)
        observer.guard.disconnect();
    pointer_observers_.clear();
    for (auto &observer : input_observers_)
        observer.guard.disconnect();
    input_observers_.clear();
    availability_index_.clear();
    for (auto &observer : focus_observers_)
        observer.guard.disconnect();
    focus_observers_.clear();
    for (auto &observer : passive_hover_observers_)
        observer.guard.disconnect();
    passive_hover_observers_.clear();
    for (const auto &entry : wheel_pass_through_)
        entry.guard.disconnect();
    wheel_pass_through_.clear();
    for (const auto &handler : handlers_)
        if (handler->owns_binding && handler->binding.is_some())
            handler->binding->disconnect();
    for (const auto &behavior : behaviors_)
        if (behavior->binding.is_some())
            behavior->binding->disconnect();
    handlers_.clear();
    behaviors_.clear();
    scopes_.close();
    arena_.close();
    contacts_.clear();
    pointers_.clear();
    pointer_cursors_.clear();
    cursor_pointer_ = None();
    native_pointer_cursor_ = None();
    text_clients_.clear();
    clipboard_ = None();
    clipboard_pending_.clear();
    delivered_text_state_ = None();
    update_ = None();
    completed_frame_ = None();
    return Ok(empty {});
}

auto EventContext::document() -> UiDocument & { return router_.document_; }
auto EventContext::restart_text_input() -> Result<empty, InputError> {
    return router_.restart_text_input(event_.current);
}
auto EventContext::request_clipboard(ClipboardRead read, ClipboardScope scope) -> Result<ClipboardRequest<ClipEntry>, ClipboardError> {
    return router_.request_clipboard(event_.current, read, scope);
}
auto EventContext::request_clipboard_write(ref<str> text, ClipboardScope scope)
    -> Result<ClipboardRequest<void>, ClipboardError> {
    return router_.request_clipboard_write(event_.current, event_.input.activation, text, scope);
}
auto EventContext::visual(UiId id) const -> const UiVisual * { return router_.update_->get(id); }
auto EventContext::content_position() const -> Option<Point> {
    auto node = visual(event_.current);
    return node ? node->content_position(host_local_ ? *host_local_ : event_.local) : None<Point>();
}
auto EventContext::completed_content(UiId id, Serial source_id) const -> Result<Option<FrameContent>, FrameError> {
    return router_.completed_content(id, source_id);
}

auto EventContext::completed_image(UiId id, Serial image_id) const -> Result<Option<FrameImage>, FrameError> {
    return router_.completed_image(id, image_id);
}
auto EventContext::hit_within() const -> bool {
    if (host_local_ && !modifier_contains_)
        return false;
    const auto snapshot = &*router_.update_;
    empty ignore;
    auto hit = HitTest::target_at_observing(*snapshot, event_.input.position, [](UiId) {
        return true;
    },
                                            ignore,
                                            [this](const UiVisual &node, Point local, bool ordinary) {
                                                return router_.hit_self(node, local, ordinary);
                                            });
    if (hit.is_none())
        return false;
    auto cursor = hit;
    while (cursor) {
        if (*cursor == event_.current)
            return true;
        cursor = router_.update_->get(*cursor)->parent;
    }
    return false;
}
auto EventContext::context_menu_request() const -> Option<ContextMenuRequest> {
    if (prevented_ || event_.phase == RoutePhase::Capture)
        return None();
    const auto &input = event_.input;
    if (input.type == EventType::KeyDown && !input.repeat &&
        ((input.key == Key::Menu && input.modifiers == Modifiers {}) ||
         (input.key == Key::F10 && input.modifiers == Modifiers { .shift = true }))) {
        const auto &snapshot = *router_.update_;
        const auto *target = snapshot.get(event_.target);
        if (!target)
            return None();
        const auto &rect = target->layout_bounds;
        const Point center { rect.x + rect.width / 2, rect.y + rect.height / 2 };
        auto transform = snapshot.local_to_surface(event_.current);
        auto local = snapshot.map_point(event_.target, event_.current, center);
        if (!transform || !local)
            return None();
        auto position = transform->map(*local);
        if (!finite(position.x) || !finite(position.y))
            return None();
        return Some(ContextMenuRequest { position, *local, true, *transform });
    }
    const bool release = router_.context_menu_trigger_ == ContextMenuTrigger::Release;
    if (input.button != PointerButton::Secondary || input.pointer_kind == PointerKind::Touch ||
        input.type != (release ? EventType::PointerUp : EventType::PointerDown))
        return None();
    const auto *pointer = router_.pointer(input.pointer, input.device);
    if (!pointer || !pointer->context_click || pointer->claimed || !pointer->inside_window ||
        pointer->sequence != input.sequence || (release && !hit_within()))
        return None();
    auto transform = router_.update_->local_to_surface(event_.current);
    if (!transform)
        return None();
    return Some(ContextMenuRequest { input.position, event_.local, false, *transform });
}
auto EventContext::capture_pointer(PointerCaptureMode mode) -> Result<empty, InputError> {
    if (retiring_)
        return Err(InputError::InvalidSequence);
    return router_.command({ .type = EventRouter::CommandType::Capture, .pointer = event_.input.pointer, .target = Some(UiId(event_.current)), .device = event_.input.device, .capture_mode = mode, .registration = registration_ });
}
auto EventContext::release_pointer() -> Result<empty, InputError> {
    if (retiring_)
        return Ok(empty {});
    return router_.command(
        { EventRouter::CommandType::Release, event_.input.pointer, Some(UiId(event_.current)), {}, event_.input.device });
}
void EventContext::retain_focus_on_pointer_press() {
    if (event_.input.type == EventType::PointerDown)
        router_.retain_pointer_focus_ = true;
}

auto EventContext::focus() -> Result<empty, InputError> {
    auto origin = FocusOrigin::Programmatic;
    switch (event_.input.type) {
    case EventType::KeyDown:
    case EventType::KeyUp:
        origin = FocusOrigin::Keyboard;
        break;
    case EventType::PointerDown:
    case EventType::PointerUp:
    case EventType::PointerMove:
    case EventType::PointerEnter:
    case EventType::PointerLeave:
    case EventType::CaptureGained:
        origin = FocusOrigin::Pointer;
        break;
    default:
        break;
    }
    return router_.request_focus(Some(UiId(event_.current)), FocusDirection::Enter, origin);
}

auto EventContext::focused_text_link() const -> Option<Serial> {
    return router_.focused_text_link(event_.current);
}

auto EventContext::focus_revision() const -> Serial { return router_.focus_revision(); }

auto EventContext::activate_text_link(Serial id) -> bool {
    return event_.phase == RoutePhase::Target && router_.activate_text_link(event_.current, id);
}
EventContext::EventContext(EventRouter &router, const RoutedEvent &event, bool &stopped, bool &prevented, Point &remaining_scroll)
    : router_(router), event_(event), stopped_(stopped), prevented_(prevented),
      remaining_scroll_(remaining_scroll) {}

EventRouter::BehaviorEntry::BehaviorEntry(UiId id, NodeStateKey key) : target(id), role(key) {}

EventRouter::Handler::Handler(ConnectionId id, UiId target, EventType type, RoutePhase phase)
    : id(id), target(target), type(type), phase(phase) {}

EventRouter::BehaviorEntry::~BehaviorEntry() = default;

EventRouter::Handler::~Handler() = default;

void EventRouter::set_registration_group(Serial group, bool *registered) {
    registration_group_ = group;
    group_registered_ = registered;
    arena_.set_registration_group(group, registered);
}

void EventRouter::watch_route_guard(const BindingGuard &guard) {
    if (!prune_requested_ && !document_.bindings().tracks_disconnect(guard))
        polled_routes_.push(BindingGuard(guard));
}

auto EventRouter::node_routes(UiId id) -> NodeRoutes * {
    index_routes();
    return usize(id.slot) < node_routes_.len() ? &node_routes_[usize(id.slot)] : nullptr;
}

void EventRouter::begin_input_batch() {
    if (!busy_ && route_disconnect_revision_ != document_.bindings().disconnect_revision())
        prune_requested_ = true;
}

auto EventRouter::restore_focus(const FocusBookmark &bookmark) -> Result<bool, InputError> {
    if (!update_ || focus_)
        return Ok(false);
    auto target = scopes_.restore_target(*update_, { bookmark, false }, [this](const InputSnapshot &snapshot, UiId id) {
        return focus_request_eligible(snapshot, id);
    });
    if (!target)
        return Ok(false);
    auto restored = request_focus(target, FocusDirection::Enter, FocusOrigin::Restored);
    return restored.is_ok() ? Result<bool, InputError>(Ok(true))
                            : Result<bool, InputError>(Err(restored.unwrap_err()));
}

auto EventRouter::open_scope(UiId root, InputScopeOptions options, BindingGuard guard)
    -> Result<InputScopeRegistration, InputError> {
    return scopes_.open(root, options, guard);
}

auto EventRouter::set_scope_options(const InputScopeRegistration &scope, InputScopeOptions options)
    -> Result<empty, InputError> {
    return scopes_.set_options(scope, options);
}

auto EventRouter::pointer_scope_allows(UiId target) const -> bool {
    return !closed_ && update_ && scopes_.allows(*update_, target, true);
}

auto EventRouter::bookmark_focus() const -> FocusBookmark {
    return update_.is_some() ? scopes_.bookmark(*update_, focus_) : FocusBookmark {};
}

auto EventRouter::snapshot() const -> Option<InputSnapshot> {
    return update_.is_some() ? Some(InputSnapshot(*update_)) : None<InputSnapshot>();
}

auto EventRouter::restart_text_input(UiId client) -> Result<empty, InputError> {
    if (text_client_ != Some(client))
        return Err(InputError::Unavailable);
    return command({ CommandType::RestartText, 0, Some(client) });
}

auto EventRouter::focus_when_ready(UiId target, Option<ScopeId> scope, BindingGuard guard, FocusRequestTarget kind)
    -> Result<FocusRequestId, InputError> {
    return scopes_.request(target, scope, guard, kind);
}

auto EventRouter::request_focus(Option<UiId> target, FocusDirection direction,
                                FocusOrigin origin) -> Result<empty, InputError> {
    if (!target && direction == FocusDirection::Enter)
        direction = FocusDirection::Exit;
    return command({ .type = CommandType::Focus, .target = target, .direction = direction, .focus_origin = origin, .report_focus_refusal = true });
}

auto EventRouter::clear_focus(bool force) -> Result<empty, InputError> {
    return command({ .type = CommandType::Focus, .direction = FocusDirection::Exit, .force_focus = force, .report_focus_refusal = true });
}

EventRouter::EventRouter(UiDocument &document)
    : document_(document), node_routes_(detail::document_allocator()) {}

EventRouter::BehaviorEdit::~BehaviorEdit() {
    if (!published_)
        for (auto &binding : bindings_)
            binding.disconnect();
}

EventRouter::BehaviorEdit::BehaviorEdit() = default;

EventRouter::RegistrationScope::RegistrationScope(EventRouter &router, Serial group, bool &registered)
    : router_(router), previous_(router.registration_group_), was_registered_(router.group_registered_) {
    router_.set_registration_group(group, &registered);
}

EventRouter::RegistrationScope::~RegistrationScope() { router_.set_registration_group(previous_, was_registered_); }

} // namespace vui
