module vui.controls;
import rstd;
import :slider;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
auto detail::SliderTouchGesture::Recognizer::observe(InputContext &context, const InputPacket &packet)
    -> InputDecision {
    const auto &input = packet.input;
    if (input.pointer_kind != PointerKind::Touch)
        return InputDecision::reject();
    if (!press || press->pointer != context.pointer() ||
        (input.type != EventType::PointerMove && input.type != EventType::PointerUp))
        return {};
    const auto transform = context.snapshot().content_to_surface(press->coordinates);
    const auto inverse = transform.is_ok() ? transform->inverse() : None<Transform>();
    if (!inverse) {
        press = None();
        return InputDecision::reject();
    }
    const auto local = inverse->map(input.position);
    const auto origin = inverse->map(press->origin);
    const auto dx = rstd::f64(local.x - origin.x).abs().to_primitive();
    const auto dy = rstd::f64(local.y - origin.y).abs().to_primitive();
    constexpr auto slop = PanOptions {}.threshold;
    if (dx * dx + dy * dy < slop * slop)
        return {};
    const auto along = press->axis == SliderAxis::Horizontal ? dx : dy;
    const auto across = press->axis == SliderAxis::Horizontal ? dy : dx;
    if (!finite(dx) || !finite(dy) || input.type == EventType::PointerUp || along <= across) {
        press = None();
        return InputDecision::reject();
    }
    press->claiming = true;
    return InputDecision::accept();
}

void detail::SliderTouchGesture::Recognizer::cancel(InputContext &context, CancelReason) {
    if (press && press->pointer == context.pointer())
        press = None();
}

auto detail::SliderTouchGesture::connect(UiSession &session, UiId id) -> Result<empty, ControlError> {
    auto recognizer = rstd::rc::make_rc<Recognizer>();
    auto registration = session.input().arena().bind(id, recognizer.downgrade());
    if (registration.is_err())
        return Err(ControlError { {}, Some(registration.unwrap_err()) });
    registration_ = rstd::move(registration).unwrap();
    recognizer_ = Some(rstd::move(recognizer));
    return Ok(empty {});
}

void detail::SliderTouchGesture::begin(const InputEvent &input, UiId coordinates, SliderAxis axis) {
    recognizer_->get()->press = Some(Recognizer::Press { { input.device, input.pointer }, input.position, coordinates, axis });
}

auto detail::SliderTouchGesture::pending() const -> bool {
    return recognizer_ && recognizer_->get()->press.is_some();
}

auto detail::SliderTouchGesture::matches(PointerKey pointer) const -> bool {
    return pending() && recognizer_->get()->press->pointer == pointer;
}

auto detail::SliderTouchGesture::take_capture(PointerKey pointer) -> bool {
    if (!matches(pointer) || !recognizer_->get()->press->claiming)
        return false;
    clear();
    return true;
}

void detail::SliderTouchGesture::cancel(const RoutedEvent &event) {
    if (!matches({ event.input.device, event.input.pointer }))
        return;
    // A claim cancels the old hit target before capture moves from the child to the slider.
    if (event.input.cancel_reason == CancelReason::Superseded && event.target != event.current &&
        recognizer_->get()->press->claiming)
        return;
    clear();
}

void detail::SliderTouchGesture::clear() {
    if (recognizer_)
        recognizer_->get()->press = None();
}

auto SliderOptions::valid() const -> bool {
    return finite(minimum) && finite(maximum) && maximum > minimum && finite(maximum - minimum) && finite(step) &&
           step >= 0 && step <= maximum - minimum && finite(keyboard_step) && keyboard_step > 0 &&
           (axis == SliderAxis::Horizontal || axis == SliderAxis::Vertical);
}

auto SliderOptions::bounded(Scalar value) const -> Scalar {
    value = value < minimum ? minimum : value > maximum ? maximum
                                                        : value;
    if (step > 0 && value != maximum)
        value = minimum + rstd::f64((value - minimum) / step).round_ties_even().to_primitive() * step;
    return value < minimum ? minimum : value > maximum ? maximum
                                                       : value;
}

auto detail::slider_key_target(const SliderOptions &options, Scalar value, Key key) -> Option<Scalar> {
    if (key == Key::Home)
        return Some(Scalar(options.minimum));
    if (key == Key::End)
        return Some(Scalar(options.maximum));
    const auto vertical = options.axis == SliderAxis::Vertical;
    const auto step = options.step > 0 ? options.step : options.keyboard_step;
    if (key == Key::PageUp || key == Key::PageDown) {
        const auto intervals = (options.maximum - options.minimum) / step;
        const auto page = rstd::min(Scalar(10), rstd::cmp::max(Scalar(1), rstd::f64(intervals / 10).floor().to_primitive()));
        return Some(value + (key == Key::PageUp ? page : -page) * step);
    }
    const auto increment = options.reversed ? -step : step;
    if (key == (vertical ? Key::Up : Key::Left))
        return Some(value - increment);
    if (key == (vertical ? Key::Down : Key::Right))
        return Some(value + increment);
    return None();
}

auto SliderState::geometry(UiId id, Point local) const -> Option<Geometry> {
    auto snapshot = session_.input().snapshot();
    if (snapshot.is_none())
        return None();
    auto source = snapshot->get(id);
    if (!source)
        return None();
    auto source_point = source->content_position(local);
    if (source_point.is_none())
        return None();
    if (composed_value_.is_some()) {
        if (source->children.len() != usize(2))
            return None();
        auto range = snapshot->get(source->children[usize(0)]);
        auto thumb = snapshot->get(source->children[usize(1)]);
        if (!range || range->layout_slot.is_none() || !thumb || thumb->layout_slot.is_none())
            return None();
        auto track = *range->layout_slot;
        auto handle = *thumb->layout_slot;
        handle.x -= track.x;
        handle.y -= track.y;
        bool horizontal = options_.axis == SliderAxis::Horizontal;
        return Some(Geometry { { source_point->x - track.x, source_point->y - track.y },
                               horizontal ? track.width : track.height,
                               horizontal ? handle.width : handle.height,
                               handle });
    }
    auto range = parts_.range.valid() ? parts_.range : id;
    auto node = snapshot->get(range);
    if (!node)
        return None();
    auto transform = snapshot->content_transform_to(id, range);
    if (transform.is_err())
        return None();
    auto mapped = transform->map(*source_point);
    if (!finite(mapped.x) || !finite(mapped.y))
        return None();
    auto size = node->content_geometry.size;
    Geometry result { mapped, options_.axis == SliderAxis::Horizontal ? size.width : size.height };
    if (parts_.handle.valid()) {
        auto thumb = snapshot->get(parts_.handle);
        if (!thumb)
            return None();
        auto bounds = thumb->content_geometry.size;
        const Point corners[] { { 0, 0 }, { bounds.width, 0 }, { 0, bounds.height }, { bounds.width, bounds.height } };
        auto handle_transform = snapshot->content_transform_to(parts_.handle, range);
        if (handle_transform.is_err())
            return None();
        Scalar left {}, top {}, right {}, bottom {};
        bool first = true;
        for (auto corner : corners) {
            auto point = handle_transform->map(corner);
            if (!finite(point.x) || !finite(point.y))
                return None();
            if (first) {
                left = right = point.x;
                top = bottom = point.y;
                first = false;
            } else {
                left = rstd::cmp::min(left, point.x);
                right = rstd::cmp::max(right, point.x);
                top = rstd::cmp::min(top, point.y);
                bottom = rstd::cmp::max(bottom, point.y);
            }
        }
        result.handle = { left, top, right - left, bottom - top };
        result.handle_length = options_.axis == SliderAxis::Horizontal ? right - left : bottom - top;
    }
    return Some(result);
}

auto SliderState::value_at(const Geometry &geometry) const -> Scalar {
    auto coordinate = options_.axis == SliderAxis::Horizontal ? geometry.point.x : geometry.point.y;
    auto ratio = (coordinate - grab_ * geometry.handle_length) / geometry.length;
    if (options_.reversed)
        ratio = 1 - ratio;
    return options_.minimum + ratio * (options_.maximum - options_.minimum);
}

auto SliderState::describe() -> Result<empty, UiError> {
    return session_.semantics().set_default(id_, {
                                                     .role = SemanticsRole::Slider,
                                                     .label = label_.clone(),
                                                     .value = rstd::format("{}", value_),
                                                     .actions = semantics_action_mask(SemanticsAction::Increment) | semantics_action_mask(SemanticsAction::Decrement) | semantics_action_mask(SemanticsAction::Focus),
                                                     .merge_descendants = true,
                                                     .progress = Some(SemanticsProgress { options_.minimum, options_.maximum, Some(Scalar(value_)) }),
                                                 });
}

auto SliderState::refresh_semantics() -> Result<empty, UiError> {
    if (!id_.valid() || semantics_pending_)
        return Ok(empty {});
    auto &ui = session_.document();
    if (!ui.routing())
        return describe();
    auto deferred = ui.defer([id = id_](UiDocument &ui) -> Result<empty, UiError> {
        auto state = ui.state<SliderState>(id);
        if (!state)
            return Ok(empty {});
        state->semantics_pending_ = false;
        return state->describe();
    });
    if (deferred.is_err())
        return Err(deferred.unwrap_err());
    semantics_pending_ = true;
    return Ok(empty {});
}

auto SliderState::refresh_presentation(bool position_changed) -> Result<empty, UiError> {
    if (composed_value_.is_none() || !id_.valid())
        return Ok(empty {});
    auto &ui = session_.document();
    if (position_changed) {
        auto placed = ui.invalidate_placement(id_);
        if (placed.is_err())
            return Err(placed.unwrap_err());
    }
    const UiId targets[] { id_, parts_.range, parts_.handle };
    for (auto target : targets) {
        if (!ui.valid(target))
            continue;
        auto painted = ui.invalidate_paint(target);
        if (painted.is_err())
            return Err(painted.unwrap_err());
    }
    return Ok(empty {});
}

void SliderState::refresh_pressed() {
    const auto active = pressed();
    if (rstd::exchange(presented_pressed_, active) != active)
        (void)refresh_presentation(false);
}

void SliderState::start_drag(PointerKey pointer, Option<Scalar> value) {
    pointer_ = Some(pointer);
    presented_pressed_ = true;
    drag_phase_.emit(SliderDragPhase::Started).unwrap();
    if (value)
        write(*value);
    (void)refresh_presentation(false);
}

void SliderState::clear_press(SliderDragPhase phase) {
    capture_press_ = None();
    touch_.clear();
    touch_tap_ = None();
    if (pointer_.is_none()) {
        refresh_pressed();
        return;
    }
    pointer_ = None();
    presented_pressed_ = false;
    (void)refresh_presentation(false);
    drag_phase_.emit(phase).unwrap();
    change_finished_.emit().unwrap();
}

auto SliderState::configure(SliderOptions options, ref<str> label, Scalar value) -> Result<empty, UiError> {
    if (composed_value_.is_none() || !options.valid() || !finite(value) || value < options.minimum ||
        value > options.maximum)
        return Err(UiError::InvalidValue);
    const auto range_changed = options.minimum != options_.minimum || options.maximum != options_.maximum;
    const auto next = options.bounded(*composed_value_ != value || range_changed ? value : value_);
    const auto value_changed = value_ != next;
    const auto label_changed = label_.as_str() != label;
    const auto position_changed = value_changed || options.reversed != options_.reversed || range_changed;
    options_ = options;
    value_ = next;
    composed_value_ = Some(value);
    if (label_changed)
        label_ = String::make(label);
    if (position_changed) {
        auto refreshed = refresh_presentation(true);
        if (refreshed.is_err())
            return Err(refreshed.unwrap_err());
    }
    if (value_changed || label_changed)
        return refresh_semantics();
    return Ok(empty {});
}

auto SliderState::set(Scalar value) -> Result<empty, UiError> {
    if (!finite(value) || value < options_.minimum || value > options_.maximum)
        return Err(UiError::InvalidValue);
    value = options_.bounded(value);
    if (value == value_)
        return Ok(empty {});
    auto previous = value_;
    value_ = value;
    auto updated = refresh_semantics();
    if (updated.is_err())
        value_ = previous;
    if (updated.is_err())
        return updated;
    return refresh_presentation(true);
}

auto SliderState::write(Scalar value) -> bool {
    value = options_.bounded(value);
    if (value == value_)
        return false;
    value_ = value;
    refresh_semantics();
    (void)refresh_presentation(true);
    changed_.emit(value_).unwrap();
    return true;
}

auto SliderState::connect(UiId id) -> Result<empty, ControlError> {
    if (availability_.alive() && id_ == id)
        return Ok(empty {});
    auto connected = session_.input().on_pointer_availability_changed(id, [&session = session_, id](bool available) {
        if (!available)
            if (auto state = session.document().state<SliderState>(id))
                state->clear_press();
    });
    if (connected.is_err())
        return Err(ControlError { {}, Some(connected.unwrap_err()) });
    id_ = id;
    auto described = describe();
    if (described.is_err())
        return Err(ControlError { Some(described.unwrap_err()), {} });
    auto gesture = touch_.connect(session_, id);
    if (gesture.is_err())
        return gesture;
    availability_ = rstd::move(connected).unwrap();
    return Ok(empty {});
}

auto SliderState::parts(UiDocument &ui, SliderParts value) -> Result<empty, UiError> {
    if (pointer_.is_some() || touch_.pending() || composed_value_.is_some())
        return Err(UiError::InvalidValue);
    if ((value.range.valid() && !ui.valid(value.range)) || (value.handle.valid() && !ui.valid(value.handle)))
        return Err(UiError::InvalidId);
    parts_ = value;
    return Ok(empty {});
}

void SliderState::handle(EventContext &context, const RoutedEvent &event) {
    const auto &input = event.input;
    PointerKey pointer { input.device, input.pointer };
    if (input.type == EventType::CaptureLost || input.type == EventType::PointerCancel) {
        touch_.cancel(event);
        if (pointer_ == Some(pointer)) {
            clear_press();
        } else if (capture_press_ && capture_press_->pointer == pointer) {
            capture_press_ = None();
        }
        refresh_pressed();
        return;
    }
    if (input.type == EventType::CaptureGained) {
        if (event.target != event.current)
            return;
        if (touch_.take_capture(pointer)) {
            touch_tap_ = None();
            start_drag(pointer, None());
        } else if (capture_press_ && capture_press_->pointer == pointer && capture_press_->sequence == input.sequence) {
            auto value = capture_press_->value;
            capture_press_ = None();
            start_drag(pointer, value);
        }
        return;
    }
    if (input.type == EventType::FocusGained || input.type == EventType::FocusLost) {
        if (event.target == event.current)
            (void)refresh_presentation(false);
        return;
    }
    auto increment = options_.step > 0 ? options_.step : options_.keyboard_step;
    if (input.type == EventType::SemanticAction) {
        if (event.target != event.current || context.default_prevented())
            return;
        const auto action = input.semantic_action;
        if (action != SemanticsAction::Increment && action != SemanticsAction::Decrement)
            return;
        if (write(value_ + (action == SemanticsAction::Increment ? increment : -increment))) {
            change_finished_.emit().unwrap();
            context.prevent_default();
            context.stop_propagation();
        }
        return;
    }
    if (input.type == EventType::KeyDown || input.type == EventType::KeyUp) {
        if (event.target != event.current || input.modifiers.alt || input.modifiers.control || input.modifiers.meta)
            return;
        const auto next = detail::slider_key_target(options_, value_, input.key);
        if (!next)
            return;
        if (input.type == EventType::KeyDown)
            write(*next);
        else
            change_finished_.emit().unwrap();
        context.prevent_default();
        context.stop_propagation();
        return;
    }
    if (input.type != EventType::PointerDown && input.type != EventType::PointerMove &&
        input.type != EventType::PointerUp)
        return;
    const auto touch = input.pointer_kind == PointerKind::Touch;
    if (input.type == EventType::PointerUp && touch && touch_.matches(pointer)) {
        auto value = touch_tap_;
        clear_press();
        if (value)
            write(*value);
        change_finished_.emit().unwrap();
        context.prevent_default();
        context.stop_propagation();
        return;
    }
    if (input.type != EventType::PointerDown && pointer_ != Some(pointer)) {
        if (capture_press_ && capture_press_->pointer == pointer)
            capture_press_ = None();
        refresh_pressed();
        return;
    }
    if (input.type != EventType::PointerMove && !touch &&
        input.button != PointerButton::Primary)
        return;
    if (input.type == EventType::PointerDown) {
        if (pointer_ || touch_.pending())
            return;
        capture_press_ = None();
    }
    auto shape = geometry(event.current, event.local);
    if (!shape || !finite(shape->length) || shape->length <= 0 || !finite(shape->point.x) ||
        !finite(shape->point.y) || !shape->handle.valid()) {
        if (pointer_.is_some()) {
            clear_press();
            context.release_pointer();
        }
        return;
    }
    if (input.type == EventType::PointerDown) {
        const auto capture = input.pointer_kind == PointerKind::Mouse ? PointerCaptureMode::Exclusive
                                                                      : PointerCaptureMode::Routed;
        if (!touch && context.capture_pointer(capture).is_err())
            return;
        if (!touch && options_.focus_on_press)
            (void)context.focus();
        grab_ = 0;
        const auto on_handle = shape->handle_length > 0 && shape->handle.contains(shape->point);
        if (on_handle) {
            auto coordinate = options_.axis == SliderAxis::Horizontal ? shape->point.x : shape->point.y;
            auto start = options_.axis == SliderAxis::Horizontal ? shape->handle.x : shape->handle.y;
            grab_ = (coordinate - start) / shape->handle_length - .5;
        }
        const auto value = on_handle ? None<Scalar>() : Some(value_at(*shape));
        if (touch) {
            const auto coordinates = composed_value_.is_none() && parts_.range.valid() ? parts_.range : event.current;
            touch_.begin(input, coordinates, options_.axis);
            touch_tap_ = value;
        } else if (session_.input().captured(pointer.pointer, pointer.device) == Some(event.current)) {
            start_drag(pointer, value);
        } else {
            // The router applies the capture request after this event.
            capture_press_ = Some(CapturePress { pointer, input.sequence, value });
        }
        refresh_pressed();
    } else {
        write(value_at(*shape));
        if (input.type == EventType::PointerUp) {
            clear_press(SliderDragPhase::Finished);
            context.release_pointer();
        }
    }
    context.prevent_default();
    context.stop_propagation();
}

auto Slider::attach(UiSession &session, UiId id, SliderOptions options, ref<str> label) -> Result<empty, ControlError> {
    auto &ui = session.document();
    if (!options.valid())
        return Err(ControlError { Some(UiError::InvalidValue), {} });
    if (!ui.valid(id) || ui.state<SliderState>(id))
        return Err(ControlError { Some(UiError::InvalidId), {} });
    auto attached = ui.attach_state(id, SliderState(session, options, label));
    if (attached.is_err())
        return Err(ControlError { Some(attached.unwrap_err()), {} });
    auto behavior = session.input().attach_behavior<SliderState>(id);
    if (behavior.is_err())
        return Err(ControlError { {}, Some(behavior.unwrap_err()) });
    return ui.state<SliderState>(id)->connect(id);
}

auto Slider::create(UiSession &session, NodeStyle style, SliderOptions options, ref<str> label)
    -> Result<UiId, ControlError> {
    if (!options.valid())
        return Err(ControlError { Some(UiError::InvalidValue), {} });
    style.focusable = true;
    auto created = session.document().create<Stack>(style);
    if (created.is_err())
        return Err(ControlError { Some(created.unwrap_err()), {} });
    auto attached = attach(session, *created, options, label);
    if (attached.is_err()) {
        session.document().destroy(*created);
        return Err(attached.unwrap_err());
    }
    return Ok(*created);
}
} // namespace vui
