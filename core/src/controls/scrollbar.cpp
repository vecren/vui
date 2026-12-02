module vui.controls;
import :scrollbar;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
auto ScrollbarOptions::valid() const -> bool {
    Scalar insets[]{handle_insets.left, handle_insets.top, handle_insets.right, handle_insets.bottom};
    for (auto value : insets)
        if (!finite(value) || value < 0 || value > 1048576)
            return false;
    return (axis == ScrollbarAxis::Horizontal || axis == ScrollbarAxis::Vertical) && finite(minimum_handle) &&
           minimum_handle >= 0 && minimum_handle <= 1048576 && finite(line_step) && line_step > 0 && line_step <= 1 &&
           (page_step == ScrollbarPageStep::Viewport || page_step == ScrollbarPageStep::HandleFraction) &&
           finite(track_quantum) && track_quantum >= 0 && track_quantum <= 1 && finite(maximum_handle_fraction) &&
           maximum_handle_fraction >= 0 && maximum_handle_fraction <= 1 &&
           (track_press == ScrollbarTrackPress::Page || track_press == ScrollbarTrackPress::Jump);
}

auto ScrollbarLayout::bounds(Size size) const -> Rect {
    bool vertical = options.axis == ScrollbarAxis::Vertical;
    auto track = vertical ? size.height : size.width;
    auto handle = length(track);
    auto start = (track - handle) * value.position;
    Rect rect = vertical ? Rect{0, start, size.width, handle} : Rect{start, 0, handle, size.height};
    const auto &insets = options.handle_insets;
    rect.x += insets.left;
    rect.y += insets.top;
    rect.width = rstd::cmp::max(Scalar(0), rect.width - insets.left - insets.right);
    rect.height = rstd::cmp::max(Scalar(0), rect.height - insets.top - insets.bottom);
    return rect;
}

auto ScrollbarState::status() const -> ScrollbarStatus {
    ScrollbarStatus result{value_,
                           pointer_.is_some() && !repeating_,
                           repeating_,
                           false,
                           thumb_pressed_,
                           !hover_.is_empty(),
                           pointer_.is_some(),
                           drag_moved_};
    if (result.track_hovered) {
        auto bounds = ScrollbarLayout{options_, value_}.bounds(hover_size_);
        for (const auto &hover : hover_)
            result.thumb_hovered |= bounds.contains(hover.position);
    }
    return result;
}

void ScrollbarState::publish_status(UiId id) {
    if (!status_changed_)
        return;
    auto current = status();
    if (current == published_)
        return;
    auto previous = rstd::exchange(published_, current);
    auto signal = status_changed_.clone();
    if (signal.get()->emit(current).is_err()) {
        published_ = previous;
        session_.document()
            .defer(id, lifetime_.guard(),
                   [id](UiDocument &ui) -> Result<empty, UiError> {
                       if (auto state = ui.state<ScrollbarState>(id))
                           state->publish_status(id);
                       return Ok(empty{});
                   })
            .unwrap();
    }
}

void ScrollbarState::cancel_press() {
    if (!pointer_)
        return;
    const auto pointer = *pointer_;
    clear_press();
    session_.input().release_input(slice<PointerKey>::from_raw_parts(&pointer, usize(1)));
}

void ScrollbarState::write(UiDocument &ui, UiId id, Scalar value, bool dragging) {
    value = bounded(value);
    if (value_.size == 1)
        value = 0;
    if (value == value_.position)
        return;
    auto next = value_;
    next.position = value;
    update_value(ui, id, next).unwrap();
    drag_moved_ |= dragging;
    if (scroll_.valid()) {
        const auto target = scroll_;
        const auto generation = generation_;
        ScrollbarActivity change;
        if (!scroll_activity_.active())
            ScrollView::start_scrollbar_activity(ui, target, change);
        if (generation_ == generation) {
            auto position = options_.reverse_scroll ? 1 - value : value;
            auto moved = ScrollView::scroll_from_scrollbar(ui, target, vertical(), position);
            if (moved.is_err() && generation_ == generation)
                unbind_scroll();
        }
    }
    changed_.emit(value).unwrap();
}

void ScrollbarState::page_at(UiId id, Point local, Size size) {
    auto rect = ScrollbarLayout{options_, value_}.bounds(size);
    if (rect.contains(local))
        return;
    auto coordinate = vertical() ? local.y : local.x,
         center = vertical() ? rect.y + rect.height / 2 : rect.x + rect.width / 2;
    auto next = bounded(value_.position + (coordinate < center ? -page() : page()));
    if (options_.track_quantum > 0)
        next = bounded(__builtin_roundeven(next / options_.track_quantum) * options_.track_quantum);
    write(session_.document(), id, next);
}

auto ScrollbarState::sample_repeat(UiId id, MotionContext &context) -> Result<MotionStatus, MotionError> {
    if (!repeating_ || pointer_.is_none())
        return Ok(MotionStatus::Idle);
    if (!session_.input().pointer_available(id)) {
        clear_press(false);
        hover_.clear();
        publish_status(id);
        return Ok(MotionStatus::Idle);
    }
    if (repeat_sampled_ != context.now_ns()) {
        repeat_sampled_ = context.now_ns();
        auto generation = press_generation_;
        session_.document()
            .defer(id, lifetime_.guard(),
                   [id, generation](UiDocument &ui) -> Result<empty, UiError> {
                       auto state = ui.state<ScrollbarState>(id);
                       if (!state || !state->repeating_ || state->press_generation_ != generation ||
                           !state->session_.input().pointer_available(id))
                           return Ok(empty{});
                       auto snapshot = state->session_.input().snapshot();
                       if (snapshot.is_none())
                           return Ok(empty{});
                       auto transform = snapshot->content_to_surface(id);
                       if (transform.is_err() || transform->inverse().is_none())
                           return Ok(empty{});
                       auto visual = snapshot->get(id);
                       if (!visual)
                           return Ok(empty{});
                       state->page_at(id, transform->inverse()->map(state->track_position_),
                                      visual->content_geometry.size);
                       state->publish_status(id);
                       return Ok(empty{});
                   })
            .unwrap();
    }
    return Ok(MotionStatus::Running);
}

auto ScrollbarState::connect_repeat(UiId id, bool enabled) -> Result<empty, ControlError> {
    if (!enabled || motion_.binding.alive())
        return Ok(empty{});
    auto repeat = rstd::rc::make_rc<Repeat>(session_, id);
    auto motion = session_.motion().bind(repeat.downgrade());
    if (motion.is_err())
        return Err(ControlError{Some(UiError::Limit), {}});
    repeat_ = rstd::move(repeat);
    motion_ = motion.unwrap();
    return Ok(empty{});
}

auto ScrollbarState::connect(UiId id) -> Result<empty, ControlError> {
    auto layout = session_.document().attach_layout<ScrollbarState>(id);
    if (layout.is_err())
        return Err(ControlError{Some(layout.unwrap_err()), {}});
    auto availability = session_.input().on_pointer_availability_changed(id, [&session = session_, id](bool available) {
        if (auto state = session.document().state<ScrollbarState>(id); state && !available) {
            state->clear_press();
            state->hover_.clear();
            state->publish_status(id);
        }
    });
    if (availability.is_err())
        return Err(ControlError{{}, Some(availability.unwrap_err())});
    availability_ = rstd::move(availability).unwrap();
    return connect_repeat(id, options_.repeat_track && options_.track_press == ScrollbarTrackPress::Page);
}

auto ScrollbarState::configure(UiId id, UiId handle, ScrollbarOptions options) -> Result<empty, ControlError> {
    auto &ui = session_.document();
    if (!options.valid() || !ui.valid(handle))
        return Err(ControlError{Some(UiError::InvalidValue), {}});
    auto connected = connect_repeat(id, options.repeat_track && options.track_press == ScrollbarTrackPress::Page);
    if (connected.is_err() || (handle_ == handle && options_ == options))
        return connected;
    auto layout = ui.invalidate_layout(id);
    if (layout.is_err())
        return Err(ControlError{Some(layout.unwrap_err()), {}});
    placed_ = None();
    handle_ = handle;
    if (options_ == options)
        return Ok(empty{});
    cancel_press();
    options_ = options;
    if (last_metrics_.is_some()) {
        auto synced = sync(ui, id, *last_metrics_);
        if (synced.is_err())
            return Err(ControlError{Some(synced.unwrap_err()), {}});
    } else
        publish_status(id);
    return Ok(empty{});
}

auto ScrollbarState::arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
    auto relation = context.child_relation(usize());
    if (relation.is_err())
        return Err(relation.unwrap_err());
    auto placed = geometry().arrange(context, size);
    if (placed.is_err())
        return placed;
    placed_ = Some(PlacedThumb{*relation, size, value_.size});
    return Ok(empty{});
}

auto ScrollbarState::refresh_geometry(UiDocument &ui, UiId id) -> Result<empty, UiError> {
    if (!placed_)
        return Ok(empty{});
    if (placed_->fraction != value_.size)
        return ui.invalidate_layout(id);
    auto rect = geometry().bounds(placed_->track);
    auto moved = ui.reposition_child(placed_->relation, {rect.x, rect.y});
    // A pending arrange or a replaced child will consume the current value.
    if (moved.is_err() && (moved.unwrap_err() == UiError::LayoutPending || moved.unwrap_err() == UiError::InvalidId))
        return Ok(empty{});
    return moved;
}

auto ScrollbarState::update_value(UiDocument &ui, UiId id, ScrollbarValue value) -> Result<empty, UiError> {
    if (!value.valid())
        return Err(UiError::InvalidValue);
    if (value.size == 1)
        value.position = 0;
    if (value == value_)
        return Ok(empty{});
    if (!layout_pending_) {
        auto queued = ui.defer([id, guard = lifetime_.guard()](UiDocument &ui) -> Result<empty, UiError> {
            auto state = guard.alive() ? ui.state<ScrollbarState>(id) : nullptr;
            if (!state)
                return Ok(empty{});
            state->layout_pending_ = false;
            return state->refresh_geometry(ui, id);
        });
        if (queued.is_err())
            return Err(queued.unwrap_err());
        layout_pending_ = true;
    }
    value_ = value;
    return Ok(empty{});
}

auto ScrollbarState::set(UiDocument &ui, UiId id, ScrollbarValue value) -> Result<empty, UiError> {
    auto updated = update_value(ui, id, value);
    if (updated.is_ok())
        publish_status(id);
    return updated;
}

auto ScrollbarState::sync(UiDocument &ui, UiId id, ViewportMetrics metrics) -> Result<empty, UiError> {
    last_metrics_ = Some(metrics);
    auto offset = vertical() ? metrics.offset.y : metrics.offset.x;
    auto maximum = vertical() ? metrics.maximum.y : metrics.maximum.x;
    auto viewport = vertical() ? metrics.viewport.height : metrics.viewport.width;
    auto extent = vertical() ? metrics.extent.height : metrics.extent.width;
    auto excess = offset < 0 ? -offset : offset > maximum ? offset - maximum : Scalar(0);
    auto position = maximum > 0 ? bounded(offset / maximum) : Scalar(0);
    if (maximum > 0 && options_.reverse_scroll)
        position = 1 - position;
    return set(ui, id, {position, extent > 0 ? bounded((viewport - excess) / extent) : Scalar(1)});
}

auto ScrollbarState::bind_scroll(UiDocument &ui, UiId id, UiId scroll) -> Result<empty, UiError> {
    if (ScrollView::content(ui, scroll).is_err())
        return Err(UiError::InvalidId);
    auto generation = generation_ + 1;
    auto binding = ScrollView::on_metrics_changed(
        ui, scroll, [&ui, id, scroll, generation, guard = lifetime_.guard()](ViewportMetrics value) {
            ui.defer(id, guard, [id, scroll, value, generation](UiDocument &ui) -> Result<empty, UiError> {
                  auto state = ui.state<ScrollbarState>(id);
                  return state && ui.valid(scroll) && state->generation_ == generation && state->scroll_ == scroll
                             ? state->sync(ui, id, value)
                             : Result<empty, UiError>(Ok(empty{}));
              }).unwrap();
        });
    if (binding.is_err())
        return Err(binding.unwrap_err());
    const auto previous = scroll_;
    metrics_ = rstd::move(binding).unwrap();
    scroll_ = scroll;
    generation_ = generation;
    last_metrics_ = None();
    if (previous != scroll) {
        cancel_press();
        if (generation_ != generation)
            return Ok(empty{});
    }
    auto metrics = ScrollView::metrics(ui, scroll);
    if (metrics.is_ok()) {
        auto queued = ui.defer(id, lifetime_.guard(),
                               [id, scroll, generation, value = *metrics](UiDocument &ui) -> Result<empty, UiError> {
                                   auto state = ui.state<ScrollbarState>(id);
                                   return state && ui.valid(scroll) && state->generation_ == generation &&
                                                  state->scroll_ == scroll
                                              ? state->sync(ui, id, value)
                                              : Result<empty, UiError>(Ok(empty{}));
                               });
        if (queued.is_err())
            return Err(queued.unwrap_err());
    }
    return Ok(empty{});
}

void ScrollbarState::unbind_scroll() {
    metrics_.disconnect();
    scroll_ = {};
    last_metrics_ = None();
    ++generation_;
    cancel_press();
}

void ScrollbarState::handle(EventContext &context, const RoutedEvent &event) {
    const auto &input = event.input;
    PointerKey pointer{input.device, input.pointer};
    bool vertical = this->vertical();
    if (input.type == EventType::PointerLeave || input.type == EventType::PointerCancel ||
        input.type == EventType::CaptureLost) {
        if (input.type != EventType::CaptureLost)
            hover_.retain([&](const auto &item) { return item.pointer != pointer; });
        if (input.type != EventType::PointerLeave && pointer_ == Some(pointer))
            clear_press();
        publish_status(event.current);
        return;
    }
    if (input.type == EventType::KeyDown) {
        if (event.target != event.current)
            return;
        Scalar next = value_.position;
        if (input.key == Key::Home)
            next = 0;
        else if (input.key == Key::End)
            next = 1;
        else if (input.key == Key::PageUp)
            next -= page();
        else if (input.key == Key::PageDown)
            next += page();
        else if (input.key == (vertical ? Key::Up : Key::Left))
            next -= options_.line_step;
        else if (input.key == (vertical ? Key::Down : Key::Right))
            next += options_.line_step;
        else
            return;
        write(context.document(), event.current, next);
        context.prevent_default();
        context.stop_propagation();
        publish_status(event.current);
        return;
    }
    if (input.type != EventType::PointerEnter && input.type != EventType::PointerDown &&
        input.type != EventType::PointerMove && input.type != EventType::PointerUp)
        return;
    auto visual = context.visual(event.current);
    if (!visual)
        return;
    auto local = context.content_position();
    if (local.is_none())
        return;
    auto size = visual->content_geometry.size;
    if (input.pointer_kind != PointerKind::Touch) {
        auto hovered = false;
        for (auto &item : hover_)
            if (item.pointer == pointer) {
                item.position = *local;
                hovered = true;
                break;
            }
        if (!hovered && input.type == EventType::PointerEnter)
            hover_.push({pointer, *local});
        hover_size_ = size;
    }
    if (input.type == EventType::PointerEnter || (input.type == EventType::PointerMove && pointer_ != Some(pointer))) {
        publish_status(event.current);
        return;
    }
    auto coordinate = vertical ? local->y : local->x;
    auto track = vertical ? size.height : size.width;
    auto geometry = ScrollbarLayout{options_, value_};
    auto rect = geometry.bounds(size);
    auto length = vertical ? rect.height : rect.width;
    auto travel = value_.size < 1 ? track - geometry.length(track) : Scalar(0);
    auto lead = vertical ? options_.handle_insets.top : options_.handle_insets.left;
    auto drag = [&](bool moving) {
        if (travel > 0)
            write(context.document(), event.current, (coordinate - lead - grab_ * length) / travel, moving);
    };
    switch (input.type) {
    case EventType::PointerDown: {
        if (pointer_.is_some() ||
            (input.pointer_kind != PointerKind::Touch && input.button != PointerButton::Primary)) {
            publish_status(event.current);
            return;
        }
        if (options_.focus_on_press)
            context.focus();
        if (scroll_.valid() && !context.document().valid(scroll_))
            unbind_scroll();
        const auto on_thumb = rect.contains(*local);
        const auto jump = options_.track_press == ScrollbarTrackPress::Jump;
        if (travel > 0 && (on_thumb || jump || options_.repeat_track)) {
            auto mode = jump ? PointerCaptureMode::Exclusive : PointerCaptureMode::Routed;
            if (context.capture_pointer(mode).is_err())
                return;
            pointer_ = Some(pointer);
            thumb_pressed_ = on_thumb;
            track_position_ = input.position;
            if (scroll_.valid()) {
                const auto target = scroll_;
                auto &ui = context.document();
                ScrollView::start_scrollbar_activity(ui, target, scroll_activity_);
                if (pointer_ != Some(pointer) || scroll_ != target)
                    return;
                if (ScrollView::stop(ui, target).is_err()) {
                    unbind_scroll();
                    return;
                }
            }
        }
        if (travel > 0 && (on_thumb || jump)) {
            if (!on_thumb)
                write(context.document(), event.current, (coordinate - lead - length / 2) / travel);
            auto actual = ScrollbarLayout{options_, value_}.bounds(size);
            auto start = vertical ? actual.y : actual.x;
            grab_ = length > 0 ? bounded((coordinate - start) / length) : Scalar(0);
        } else if (travel > 0) {
            if (options_.repeat_track) {
                repeating_ = true;
                ++press_generation_;
                repeat_sampled_ = context.document().animation_sample_time().unwrap_or(0);
                wake();
            }
            page_at(event.current, *local, size);
        }
        break;
    }
    case EventType::PointerMove:
        if (repeating_) {
            if (input.position == track_position_)
                break;
            repeating_ = false;
            ++press_generation_;
            grab_ = .5;
            wake();
        }
        drag(true);
        break;
    case EventType::PointerUp:
        if (pointer_ != Some(pointer) ||
            (input.pointer_kind != PointerKind::Touch && input.button != PointerButton::Primary)) {
            publish_status(event.current);
            return;
        }
        if (!repeating_ && (options_.track_press == ScrollbarTrackPress::Page || input.position != track_position_))
            drag(false);
        clear_press();
        context.release_pointer();
        break;
    default:
        return;
    }
    context.prevent_default();
    context.stop_propagation();
    publish_status(event.current);
}

auto Scrollbar::create(UiSession &session, UiId handle, NodeStyle style, ScrollbarOptions options)
    -> Result<UiId, ControlError> {
    auto &ui = session.document();
    if (!options.valid())
        return Err(ControlError{Some(UiError::InvalidValue), {}});
    if (!ui.valid(handle))
        return Err(ControlError{Some(UiError::InvalidId), {}});
    style.focusable = true;
    auto created = ui.create<Stack>(style);
    if (created.is_err())
        return Err(ControlError{Some(created.unwrap_err()), {}});
    auto id = *created;
    auto fail = [&](UiError error) -> Result<UiId, ControlError> {
        ui.destroy(id);
        return Err(ControlError{Some(error), {}});
    };
    auto state = ui.attach_state(id, ScrollbarState(session, handle, options));
    if (state.is_err())
        return fail(state.unwrap_err());
    auto behavior = session.input().attach_behavior<ScrollbarState>(id);
    if (behavior.is_err()) {
        ui.destroy(id);
        return Err(ControlError{{}, Some(behavior.unwrap_err())});
    }
    auto connected = ui.state<ScrollbarState>(id)->connect(id);
    if (connected.is_err()) {
        ui.destroy(id);
        return Err(connected.unwrap_err());
    }
    auto attached = ui.attach(id, handle);
    if (attached.is_err())
        return fail(attached.unwrap_err());
    return Ok(id);
}
} // namespace vui
