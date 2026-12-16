export module vui.controls:slider;
import vui;
import :types;
using rstd::rc::Rc;

export namespace vui {
using namespace rstd::prelude;
using namespace rstd::literals;
enum class SliderAxis { Horizontal,
                        Vertical };
enum class SliderDragPhase { Started,
                             Finished,
                             Cancelled };
struct SliderOptions {
    Scalar minimum {}, maximum { 1 }, step {}, keyboard_step { .1 };
    SliderAxis axis { SliderAxis::Horizontal };
    bool reversed {}, focus_on_press {};
    auto valid() const -> bool;
    auto ratio(Scalar value) const -> Scalar { return (value - minimum) / (maximum - minimum); }
    auto bounded(Scalar value) const -> Scalar;
};
struct SliderParts {
    UiId range, handle;
};
struct SliderStatus {
    Scalar value {}, ratio {};
    bool dragging {}, pressed {};
    auto drag_ratio() const -> Option<Scalar> { return dragging ? Some(Scalar(ratio)) : None<Scalar>(); }
};
}

namespace vui::detail {
class SliderTouchGesture {
    struct Recognizer {
        struct Press {
            PointerKey pointer;
            Point origin;
            UiId coordinates;
            SliderAxis axis;
            bool claiming {};
        };
        Option<Press> press;
        auto observe(InputContext &context, const InputPacket &packet) -> InputDecision;
        void cancel(InputContext &context, CancelReason);
    };
    Option<Rc<Recognizer>> recognizer_;
    ParticipantRegistration registration_;

  public:
    auto connect(UiSession &session, UiId id) -> Result<empty, ControlError>;
    void begin(const InputEvent &input, UiId coordinates, SliderAxis axis);
    auto pending() const -> bool;
    auto matches(PointerKey pointer) const -> bool;
    auto take_capture(PointerKey pointer) -> bool;
    void cancel(const RoutedEvent &event);
    void clear();
};
}

export namespace vui {
class SliderState {
    friend class Slider;
    UiSession &session_;
    SliderOptions options_;
    SliderParts parts_;
    Scalar value_, grab_ {};
    Option<Scalar> composed_value_;
    UiId id_;
    String label_;
    bool semantics_pending_ {}, presented_pressed_ {};
    Option<PointerKey> pointer_;
    struct CapturePress {
        PointerKey pointer;
        SequenceId sequence;
        Option<Scalar> value;
    };
    Option<CapturePress> capture_press_;
    detail::SliderTouchGesture touch_;
    Option<Scalar> touch_tap_;
    Binding availability_;
    Signal<void(Scalar)> changed_;
    Signal<void(SliderDragPhase)> drag_phase_;
    Signal<void()> change_finished_;
    struct Geometry {
        Point point;
        Scalar length {}, handle_length {};
        Rect handle;
    };
    auto geometry(UiId id, Point local) const -> Option<Geometry>;
    auto describe() -> Result<empty, UiError>;
    auto refresh_semantics() -> Result<empty, UiError>;
    auto refresh_presentation(bool position_changed) -> Result<empty, UiError>;
    auto pressed() const -> bool { return pointer_ || capture_press_ || touch_.pending(); }
    void refresh_pressed();
    void start_drag(PointerKey pointer, Option<Scalar> value);
    void clear_press(SliderDragPhase phase = SliderDragPhase::Cancelled);
    auto write(Scalar value) -> bool;
    auto value_at(const Geometry &geometry) const -> Scalar;
    auto on_drag_phase(UiDocument &ui, auto callback) -> Result<Binding, UiError> {
        auto connected = drag_phase_.connect(ui.bindings(), rstd::move(callback));
        return connected.is_ok() ? Result<Binding, UiError>(Ok(rstd::move(connected).unwrap()))
                                 : Result<Binding, UiError>(Err(UiError::Limit));
    }
    auto on_value_change_finished(UiDocument &ui, auto callback) -> Result<Binding, UiError> {
        auto connected = change_finished_.connect(ui.bindings(), rstd::move(callback));
        return connected.is_ok() ? Result<Binding, UiError>(Ok(rstd::move(connected).unwrap()))
                                 : Result<Binding, UiError>(Err(UiError::Limit));
    }

  public:
    SliderState(UiSession &session, SliderOptions options, ref<str> label = ""_str)
        : session_(session), options_(options), value_(options.minimum), label_(String::make(label)) {}
    SliderState(UiSession &session, SliderOptions options, ref<str> label, Scalar value)
        : SliderState(session, options, label) {
        composed_value_ = Some(value);
        value_ = options.bounded(value);
    }
    auto connect(UiId id) -> Result<empty, ControlError>;
    auto configure(SliderOptions options, ref<str> label, Scalar value) -> Result<empty, UiError>;
    auto options() const -> SliderOptions { return options_; }
    auto parts() const -> SliderParts { return parts_; }
    void layout_parts(SliderParts parts) { parts_ = parts; }
    auto parts(UiDocument &ui, SliderParts value) -> Result<empty, UiError>;
    auto set(Scalar value) -> Result<empty, UiError>;
    auto status() const -> SliderStatus { return { value_, options_.ratio(value_), pointer_.is_some(), pressed() }; }
    auto on_changed(UiDocument &ui, auto callback) -> Result<Binding, ControlError> {
        auto connected = changed_.connect(ui.bindings(), rstd::move(callback));
        if (connected.is_err())
            return Err(ControlError { Some(UiError::Limit), {} });
        return Ok(rstd::move(connected).unwrap());
    }
    void handle(EventContext &context, const RoutedEvent &event);
};
// Existing layouts and paint remain owned by the caller; status exposes the normalized value.
class Slider {
    static auto attach(UiSession &session, UiId id, SliderOptions options, ref<str> label)
        -> Result<empty, ControlError>;

  public:
    static auto create(UiSession &session, NodeStyle style = {}, SliderOptions options = {}, ref<str> label = ""_str)
        -> Result<UiId, ControlError>;
    static auto set_parts(UiDocument &ui, UiId id, SliderParts parts) -> Result<empty, UiError> {
        auto state = ui.state<SliderState>(id);
        return state ? state->parts(ui, parts) : Result<empty, UiError>(Err(UiError::InvalidId));
    }
    static auto set_value(UiDocument &ui, UiId id, Scalar value) -> Result<empty, UiError> {
        auto state = ui.state<SliderState>(id);
        return state ? state->set(value) : Result<empty, UiError>(Err(UiError::InvalidId));
    }
    static auto status(UiDocument &ui, UiId id) -> Result<SliderStatus, UiError> {
        auto state = ui.state<SliderState>(id);
        return state ? Result<SliderStatus, UiError>(Ok(state->status()))
                     : Result<SliderStatus, UiError>(Err(UiError::InvalidId));
    }
    static auto parts(UiDocument &ui, UiId id) -> Result<SliderParts, UiError> {
        auto state = ui.state<SliderState>(id);
        return state ? Result<SliderParts, UiError>(Ok(state->parts()))
                     : Result<SliderParts, UiError>(Err(UiError::InvalidId));
    }
    static auto on_changed(UiDocument &ui, UiId id, auto callback) -> Result<Binding, ControlError> {
        auto state = ui.state<SliderState>(id);
        return state ? state->on_changed(ui, rstd::move(callback))
                     : Result<Binding, ControlError>(Err(ControlError { Some(UiError::InvalidId), {} }));
    }
    // Notifies drag transitions only; connecting does not replay the current drag.
    static auto on_drag_phase(UiDocument &ui, UiId id, auto callback) -> Result<Binding, UiError> {
        auto state = ui.state<SliderState>(id);
        return state ? state->on_drag_phase(ui, rstd::move(callback))
                     : Result<Binding, UiError>(Err(UiError::InvalidId));
    }
    // Reports completion after value updates, including the end of an acquired drag that was cancelled.
    static auto on_value_change_finished(UiDocument &ui, UiId id, auto callback) -> Result<Binding, UiError> {
        auto state = ui.state<SliderState>(id);
        return state ? state->on_value_change_finished(ui, rstd::move(callback))
                     : Result<Binding, UiError>(Err(UiError::InvalidId));
    }
};
}

namespace vui::detail {
auto slider_key_target(const SliderOptions &options, Scalar value, Key key) -> Option<Scalar>;
}
