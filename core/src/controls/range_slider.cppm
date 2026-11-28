export module vui.controls:range_slider;
import :slider;
import :types;
import vui;

using namespace rstd::prelude;

export namespace vui {
struct SliderRange {
    Scalar start{}, end{1};
    auto valid(const SliderOptions &options) const -> bool;
    friend auto operator==(const SliderRange &, const SliderRange &) -> bool = default;
};

enum class RangeSliderThumb { Start, End };

struct RangeSliderStatus {
    SliderRange values, ratios;
    Option<RangeSliderThumb> dragging, focused;
};

struct RangeSliderParts {
    UiId track, start, end;
};

class RangeSliderState {
    UiSession &session_;
    SliderOptions options_;
    SliderRange values_, composed_values_;
    RangeSliderParts parts_;
    UiId id_;
    String label_;
    Signal<void(SliderRange)> changed_;
    Binding availability_;
    Option<PointerKey> pointer_;
    detail::SliderTouchGesture touch_;
    Option<RangeSliderThumb> thumb_;
    Option<Scalar> touch_tap_;
    bool semantics_pending_{};
    Scalar grab_{};

    auto thumb_id(RangeSliderThumb thumb) const -> UiId;
    auto selected(UiId target) const -> Option<RangeSliderThumb>;
    auto describe() -> Result<empty, UiError>;
    auto refresh_semantics() -> Result<empty, UiError>;
    auto refresh_presentation(bool position_changed) -> Result<empty, UiError>;
    void clear_press();
    auto write(RangeSliderThumb thumb, Scalar value) -> bool;

  public:
    RangeSliderState(UiSession &session, SliderOptions options, ref<str> label, SliderRange values);
    auto connect(UiId id) -> Result<empty, ControlError>;
    auto configure(SliderOptions options, ref<str> label, SliderRange value, RangeSliderParts parts)
        -> Result<empty, UiError>;
    auto set(SliderRange value) -> Result<empty, UiError>;
    auto status() const -> RangeSliderStatus;
    auto options() const -> SliderOptions { return options_; }
    auto parts() const -> RangeSliderParts { return parts_; }
    auto on_changed(UiDocument &ui, auto callback) -> Result<Binding, ControlError> {
        auto connected = changed_.connect(ui.bindings(), rstd::move(callback));
        if (connected.is_err())
            return Err(ControlError{Some(UiError::Limit), {}});
        return Ok(rstd::move(connected).unwrap());
    }
    void handle(EventContext &context, const RoutedEvent &event);
    void handle_thumb(EventContext &context, const RoutedEvent &event);
};

struct RangeSliderThumbState {
    void handle(EventContext &context, const RoutedEvent &event);
};

class RangeSlider {
  public:
    static auto status(UiDocument &ui, UiId id) -> Result<RangeSliderStatus, UiError>;
    static auto set_value(UiDocument &ui, UiId id, SliderRange value) -> Result<empty, UiError>;
    static auto parts(UiDocument &ui, UiId id) -> Result<RangeSliderParts, UiError>;
};
}
