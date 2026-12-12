module;
#include <rstd/macro.hpp>

module vui.controls;
import :range_slider;
import :slider;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::cmp::max;
using rstd::cmp::min;

namespace vui {
namespace {
using Thumb = RangeSliderThumb;

auto bounded(const SliderOptions &options, SliderRange range) -> SliderRange {
    return { options.bounded(range.start), options.bounded(range.end) };
}

auto coordinate(SliderAxis axis, Point point) -> Scalar {
    return axis == SliderAxis::Horizontal ? point.x : point.y;
}

auto length(SliderAxis axis, Rect rect) -> Scalar {
    return axis == SliderAxis::Horizontal ? rect.width : rect.height;
}

auto slider_increment(const SliderOptions &options) -> Scalar {
    return options.step > 0 ? options.step : options.keyboard_step;
}
}

auto SliderRange::valid(const SliderOptions &options) const -> bool {
    return options.valid() && finite(start) && finite(end) && start >= options.minimum && end <= options.maximum &&
           start <= end;
}

RangeSliderState::RangeSliderState(UiSession &session, SliderOptions options, ref<str> label, SliderRange values)
    : session_(session), options_(options), values_(bounded(options, values)), composed_values_(values),
      label_(String::make(label)) {}

auto RangeSliderState::thumb_id(Thumb thumb) const -> UiId {
    return thumb == Thumb::Start ? parts_.start : parts_.end;
}

auto RangeSliderState::selected(UiId target) const -> Option<Thumb> {
    if (!target.valid())
        return None();
    if (parts_.start == target)
        return Some(Thumb::Start);
    if (parts_.end == target)
        return Some(Thumb::End);
    return None();
}

auto RangeSliderState::status() const -> RangeSliderStatus {
    const auto current = session_.input().focused();
    return { values_, { options_.ratio(values_.start), options_.ratio(values_.end) }, pointer_ ? thumb_ : None<Thumb>(), current ? selected(*current) : None<Thumb>(), pointer_ || capture_press_ || touch_.pending() ? thumb_ : None<Thumb>() };
}

auto RangeSliderState::describe() -> Result<empty, UiError> {
    const auto attach = [&](Thumb thumb, Scalar value, Scalar low, Scalar high) -> Result<empty, UiError> {
        unsigned actions = semantics_action_mask(SemanticsAction::Focus);
        if (value < high)
            actions |= semantics_action_mask(SemanticsAction::Increment);
        if (value > low)
            actions |= semantics_action_mask(SemanticsAction::Decrement);
        const auto name = thumb == Thumb::Start ? "Start"_str : "End"_str;
        auto label = label_.is_empty() ? rstd::format("{}", name) : rstd::format("{} {}", label_.as_str(), name);
        return session_.semantics().set_default(thumb_id(thumb), {
                                                                     .role = SemanticsRole::Slider,
                                                                     .label = rstd::move(label),
                                                                     .value = rstd::format("{}", value),
                                                                     .actions = actions,
                                                                     .merge_descendants = true,
                                                                     .progress = low < high ? Some(SemanticsProgress { low, high, Some(Scalar(value)) }) : None<SemanticsProgress>(),
                                                                 });
    };
    rstd_try(attach(Thumb::Start, values_.start, options_.minimum, values_.end));
    return attach(Thumb::End, values_.end, values_.start, options_.maximum);
}

auto RangeSliderState::refresh_semantics() -> Result<empty, UiError> {
    if (semantics_pending_ || !parts_.start.valid() || !parts_.end.valid())
        return Ok(empty {});
    auto &ui = session_.document();
    if (!ui.routing())
        return describe();
    rstd_try(ui.defer([id = id_](UiDocument &ui) -> Result<empty, UiError> {
        auto state = ui.state<RangeSliderState>(id);
        if (!state)
            return Ok(empty {});
        state->semantics_pending_ = false;
        return state->describe();
    }));
    semantics_pending_ = true;
    return Ok(empty {});
}

auto RangeSliderState::refresh_presentation(bool position_changed) -> Result<empty, UiError> {
    if (!id_.valid())
        return Ok(empty {});
    auto &ui = session_.document();
    if (position_changed)
        rstd_try(ui.invalidate_placement(id_));
    for (auto target : { id_, parts_.track, parts_.start, parts_.end })
        if (ui.valid(target))
            rstd_try(ui.invalidate_paint(target));
    if (auto snapshot = session_.input().snapshot()) {
        for (auto thumb : { parts_.start, parts_.end }) {
            const auto *visual = snapshot->get(thumb);
            if (!visual)
                continue;
            for (auto child : visual->children)
                if (ui.valid(child))
                    rstd_try(ui.invalidate_paint(child));
        }
    }
    return Ok(empty {});
}

void RangeSliderState::start_drag(PointerKey pointer, Option<Scalar> value) {
    pointer_ = Some(pointer);
    if (thumb_) {
        drag_phase_.emit(SliderDragPhase::Started).unwrap();
        if (value)
            write(*thumb_, *value);
    }
    (void)refresh_presentation(false);
}

void RangeSliderState::clear_press(SliderDragPhase phase) {
    const bool was_pressed = pointer_ || capture_press_ || touch_.pending();
    capture_press_ = None();
    touch_.clear();
    touch_tap_ = None();
    const auto dragging = pointer_ && thumb_;
    thumb_ = None();
    if (!was_pressed)
        return;
    const bool captured = pointer_.is_some();
    pointer_ = None();
    (void)refresh_presentation(false);
    if (dragging)
        drag_phase_.emit(phase).unwrap();
    if (dragging || (captured && phase == SliderDragPhase::Finished))
        change_finished_.emit().unwrap();
}

auto RangeSliderState::connect(UiId id) -> Result<empty, ControlError> {
    if (availability_.alive() && id_ == id)
        return Ok(empty {});
    auto availability = rstd_try(session_.input().on_pointer_availability_changed(id,
                                                                                  [&session = session_, id](bool available) {
                                                                                      if (!available)
                                                                                          if (auto state = session.document().state<RangeSliderState>(id))
                                                                                              state->clear_press();
                                                                                  }),
                                 Err(ControlError { {}, Some(_e) }));
    id_ = id;
    rstd_try(refresh_semantics(), Err(ControlError { Some(_e), {} }));
    rstd_try(touch_.connect(session_, id));
    availability_ = rstd::move(availability);
    return Ok(empty {});
}

auto RangeSliderState::configure(SliderOptions options, ref<str> label, SliderRange values, RangeSliderParts parts)
    -> Result<empty, UiError> {
    auto &ui = session_.document();
    if (!values.valid(options))
        return Err(UiError::InvalidValue);
    if (!ui.valid(parts.track) || !ui.valid(parts.start) || !ui.valid(parts.end))
        return Err(UiError::InvalidId);

    const auto bounds_changed = options.minimum != options_.minimum || options.maximum != options_.maximum;
    const auto step_changed = options.step != options_.step;
    const auto next = bounded(options, values != composed_values_ || bounds_changed ? values : values_);
    const auto value_changed = next != values_;
    const auto label_changed = label_.as_str() != label;
    const auto parts_changed = parts_.track != parts.track || parts_.start != parts.start || parts_.end != parts.end;
    const auto position_changed = value_changed || bounds_changed || parts_changed ||
                                  options.axis != options_.axis || options.reversed != options_.reversed;
    options_ = options;
    values_ = next;
    composed_values_ = values;
    parts_ = parts;
    if (label_changed)
        label_ = String::make(label);
    if (position_changed)
        rstd_try(refresh_presentation(true));
    if (value_changed || label_changed || bounds_changed || parts_changed || step_changed)
        rstd_try(refresh_semantics());
    return Ok(empty {});
}

auto RangeSliderState::set(SliderRange values) -> Result<empty, UiError> {
    if (!values.valid(options_))
        return Err(UiError::InvalidValue);
    const auto next = bounded(options_, values);
    if (next == values_)
        return Ok(empty {});
    const auto previous = values_;
    values_ = next;
    auto updated = refresh_semantics();
    if (updated.is_err()) {
        values_ = previous;
        return updated;
    }
    return refresh_presentation(true);
}

auto RangeSliderState::write(Thumb thumb, Scalar value) -> bool {
    value = options_.bounded(value);
    auto &selected = thumb == Thumb::Start ? values_.start : values_.end;
    const auto next = thumb == Thumb::Start ? min(value, values_.end) : max(value, values_.start);
    if (next == selected)
        return false;
    selected = next;
    (void)refresh_semantics();
    (void)refresh_presentation(true);
    changed_.emit(values_).unwrap();
    return true;
}

void RangeSliderState::handle(EventContext &context, const RoutedEvent &event) {
    const auto &input = event.input;
    const PointerKey pointer { input.device, input.pointer };
    if (input.type == EventType::CaptureLost || input.type == EventType::PointerCancel) {
        touch_.cancel(event);
        if (pointer_ == Some(PointerKey(pointer)))
            clear_press();
        else if (capture_press_ && capture_press_->pointer == pointer)
            clear_press();
        return;
    }
    if (input.type == EventType::CaptureGained) {
        if (event.target != event.current)
            return;
        if (touch_.take_capture(pointer)) {
            touch_tap_ = None();
            start_drag(pointer, None());
        } else if (capture_press_ && capture_press_->pointer == pointer && capture_press_->sequence == input.sequence) {
            const auto value = capture_press_->value;
            capture_press_ = None();
            start_drag(pointer, value);
        }
        return;
    }
    const bool down = input.type == EventType::PointerDown;
    const bool up = input.type == EventType::PointerUp;
    const bool touch = input.pointer_kind == PointerKind::Touch;
    if (!down && !up && input.type != EventType::PointerMove)
        return;
    if (up && touch && touch_.matches(pointer)) {
        const auto thumb = thumb_;
        const auto value = touch_tap_;
        clear_press();
        if (thumb && value)
            write(*thumb, *value);
        change_finished_.emit().unwrap();
        context.prevent_default();
        context.stop_propagation();
        return;
    }
    if ((down || up) && !touch && input.button != PointerButton::Primary)
        return;
    if (down) {
        if (pointer_ || touch_.pending())
            return;
        clear_press();
    } else if (pointer_ != Some(PointerKey(pointer))) {
        if (capture_press_ && capture_press_->pointer == pointer)
            clear_press();
        return;
    }
    const auto position = context.content_position();
    const auto *track_node = context.visual(parts_.track);
    if (!position || !track_node || !track_node->layout_slot || length(options_.axis, *track_node->layout_slot) <= 0) {
        if (pointer_) {
            clear_press();
            (void)context.release_pointer();
        }
        return;
    }

    const auto axis = options_.axis;
    const auto track = *track_node->layout_slot;
    const auto extent = length(axis, track);
    const auto along = coordinate(axis, *position) - coordinate(axis, { track.x, track.y });
    const auto ratio_at = [&](Scalar physical) {
        const auto unit = max(Scalar(0), min(Scalar(1), physical / extent));
        return options_.reversed ? 1 - unit : unit;
    };
    const auto current = ratio_at(along);
    const auto ratios = status().ratios;
    const auto box = [&](Thumb thumb) -> Rect {
        const auto *visual = context.visual(thumb_id(thumb));
        return visual && visual->layout_slot ? *visual->layout_slot : Rect {};
    };
    const auto move_selected = [&] {
        const auto handle = box(*thumb_);
        const auto ratio = ratio_at(along - grab_ * length(axis, handle));
        write(*thumb_, options_.minimum + ratio * (options_.maximum - options_.minimum));
    };

    if (down) {
        const auto capture = input.pointer_kind == PointerKind::Mouse ? PointerCaptureMode::Exclusive
                                                                      : PointerCaptureMode::Routed;
        if (!touch && context.capture_pointer(capture).is_err())
            return;
        const auto start = box(Thumb::Start), end = box(Thumb::End);
        const auto distance_start = rstd::f64(current - ratios.start).abs().to_primitive();
        const auto distance_end = rstd::f64(current - ratios.end).abs().to_primitive();
        const auto thumb = distance_start < distance_end || (distance_start == distance_end && current < ratios.start)
                               ? Thumb::Start
                               : Thumb::End;
        const auto handle = thumb == Thumb::Start ? start : end;
        const auto handle_length = length(axis, handle);
        grab_ = 0;
        const bool on_thumb = handle_length > 0 && handle.contains(*position);
        const bool coincident = values_.start == values_.end && on_thumb;
        if (on_thumb) {
            const auto beginning = coordinate(axis, { handle.x, handle.y });
            grab_ = coordinate(axis, *position) - (beginning + handle_length / 2);
            if (!coincident)
                grab_ /= handle_length;
        }
        thumb_ = coincident ? None<Thumb>() : Some(Thumb(thumb));
        const auto value = on_thumb ? None<Scalar>()
                                    : Some(options_.minimum + current * (options_.maximum - options_.minimum));
        if (touch) {
            touch_.begin(input, event.current, axis);
            touch_tap_ = value;
            (void)refresh_presentation(false);
        } else if (session_.input().captured(pointer.pointer, pointer.device) == Some(event.current)) {
            start_drag(pointer, value);
        } else {
            capture_press_ = Some(CapturePress { pointer, input.sequence, value });
            (void)refresh_presentation(false);
        }
    } else {
        if (!thumb_) {
            const auto delta = ratio_at(along - grab_) - ratios.start;
            if (delta < -1e-9)
                thumb_ = Some(Thumb::Start);
            else if (delta > 1e-9)
                thumb_ = Some(Thumb::End);
            if (thumb_) {
                const auto handle_length = length(axis, box(*thumb_));
                grab_ = handle_length > 0 ? grab_ / handle_length : 0;
                drag_phase_.emit(SliderDragPhase::Started).unwrap();
                (void)refresh_presentation(false);
            }
        }
        if (thumb_)
            move_selected();
        if (up) {
            clear_press(SliderDragPhase::Finished);
            (void)context.release_pointer();
        }
    }
    context.prevent_default();
    context.stop_propagation();
}

void RangeSliderState::handle_thumb(EventContext &context, const RoutedEvent &event) {
    if (event.target != event.current)
        return;
    auto thumb = selected(event.current);
    if (!thumb)
        return;
    const auto &input = event.input;
    if (input.type == EventType::FocusGained || input.type == EventType::FocusLost) {
        (void)refresh_presentation(false);
        return;
    }
    const auto value = *thumb == Thumb::Start ? values_.start : values_.end;
    if (input.type == EventType::SemanticAction && !context.default_prevented()) {
        if (input.semantic_action != SemanticsAction::Increment && input.semantic_action != SemanticsAction::Decrement)
            return;
        const auto step = slider_increment(options_);
        if (!write(*thumb, value + (input.semantic_action == SemanticsAction::Increment ? step : -step)))
            return;
        change_finished_.emit().unwrap();
    } else if ((input.type == EventType::KeyDown || input.type == EventType::KeyUp) && !input.modifiers.alt && !input.modifiers.control &&
               !input.modifiers.meta) {
        auto next = detail::slider_key_target(options_, value, input.key);
        if (!next)
            return;
        if (input.type == EventType::KeyDown)
            write(*thumb, *next);
        else
            change_finished_.emit().unwrap();
    } else {
        return;
    }
    context.prevent_default();
    context.stop_propagation();
}

void RangeSliderThumbState::handle(EventContext &context, const RoutedEvent &event) {
    const auto *visual = context.visual(event.current);
    if (!visual || !visual->parent)
        return;
    if (auto state = context.document().state<RangeSliderState>(*visual->parent))
        state->handle_thumb(context, event);
}

auto RangeSlider::status(UiDocument &ui, UiId id) -> Result<RangeSliderStatus, UiError> {
    auto state = ui.state<RangeSliderState>(id);
    if (!state)
        return Err(UiError::InvalidId);
    return Ok(state->status());
}

auto RangeSlider::set_value(UiDocument &ui, UiId id, SliderRange value) -> Result<empty, UiError> {
    auto state = ui.state<RangeSliderState>(id);
    return state ? state->set(value) : Result<empty, UiError>(Err(UiError::InvalidId));
}

auto RangeSlider::parts(UiDocument &ui, UiId id) -> Result<RangeSliderParts, UiError> {
    auto state = ui.state<RangeSliderState>(id);
    if (!state)
        return Err(UiError::InvalidId);
    return Ok(state->parts());
}
}
