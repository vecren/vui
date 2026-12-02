export module vui.compose:slider;
import vui.controls;
import :element;
import :runtime;
import :callables;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::compose {
struct SliderInteractionCallbacks {
    Option<Action<void(SliderDragPhase)>> drag_phase;
    Option<Action<void()>> value_change_finished;

    auto clone() const -> SliderInteractionCallbacks {
        return {drag_phase.clone(), value_change_finished.clone()};
    }
};

struct SliderChangeFunction {
    Box<rstd::dyn<rstd::FnMut<ComposeResult<empty>(Scalar)>>> invoke;
    template <class F>
    explicit SliderChangeFunction(F changed)
        : invoke(Box<rstd::dyn<rstd::FnMut<ComposeResult<empty>(Scalar)>>>::make(
              [changed = rstd::move(changed)](Scalar value) mutable -> ComposeResult<empty> {
                  if constexpr (rstd::mtp::same_as<decltype(changed(value)), void>) {
                      changed(value);
                      return Ok(empty{});
                  } else
                      return changed(value);
              })) {}
};

auto slider_element(Element track, Element thumb, Scalar value, rstd::rc::Rc<SliderChangeFunction> changed,
                    SliderOptions options, ref<str> label, SliderInteractionCallbacks interaction,
                    rstd::source_location source) -> Element;

template <class F>
auto slider(Element track, Element thumb, Scalar value, [[clang::annotate("vui.compose.deferred.v2")]] F changed,
            SliderOptions options, ref<str> label, SliderInteractionCallbacks interaction,
            rstd::source_location source = rstd::source_location::current()) -> Element {
    return slider_element(rstd::move(track), rstd::move(thumb), value,
                          rstd::rc::make_rc<SliderChangeFunction>(rstd::move(changed)), options, label,
                          rstd::move(interaction), source);
}

// Track and thumb are decorative slots, each with one native root.
// Keep input, focus, and accessibility actions on the slider itself.
// The value initializes the slider and is applied again when changed by the caller.
template <class F>
auto slider(Element track, Element thumb, Scalar value, [[clang::annotate("vui.compose.deferred.v2")]] F changed,
            SliderOptions options = {}, ref<str> label = ""_str,
            rstd::source_location source = rstd::source_location::current()) -> Element {
    return slider(rstd::move(track), rstd::move(thumb), value, rstd::move(changed), options, label, {}, source);
}
} // namespace vui::compose

export template <>
struct rstd::Impl<rstd::clone::Clone, vui::compose::SliderInteractionCallbacks>
    : rstd::DefaultInImpl<rstd::clone::Clone, vui::compose::SliderInteractionCallbacks> {
    auto clone() const -> vui::compose::SliderInteractionCallbacks { return this->self().clone(); }
};

namespace vui::compose {
struct SliderInteractionBindings {
    SliderInteractionCallbacks callbacks;
    Binding drag_phase, value_change_finished;

    template <class SliderControl, class Slot>
    auto configure(UiDocument &ui, UiId id, rstd::rc::Weak<Slot> receiver, SliderInteractionCallbacks next)
        -> Result<empty, UiError> {
        Binding phase, finished;
        if (next.drag_phase && !drag_phase.alive()) {
            auto connected = SliderControl::on_drag_phase(ui, id, [receiver](SliderDragPhase phase) {
                if (auto live = receiver.upgrade()) {
                    auto signal = live->get()->signal.upgrade();
                    const auto &action = live->get()->interaction.callbacks.drag_phase;
                    if (signal && !signal->get()->closed && action)
                        (*action)(phase);
                }
            });
            if (connected.is_err())
                return Err(connected.unwrap_err());
            phase = connected.unwrap();
        }
        if (next.value_change_finished && !value_change_finished.alive()) {
            auto connected = SliderControl::on_value_change_finished(ui, id, [receiver] {
                if (auto live = receiver.upgrade()) {
                    auto signal = live->get()->signal.upgrade();
                    const auto &action = live->get()->interaction.callbacks.value_change_finished;
                    if (signal && !signal->get()->closed && action)
                        (*action)();
                }
            });
            if (connected.is_err())
                return Err(connected.unwrap_err());
            finished = connected.unwrap();
        }
        if (phase.alive() || !next.drag_phase)
            drag_phase = rstd::move(phase);
        if (finished.alive() || !next.value_change_finished)
            value_change_finished = rstd::move(finished);
        callbacks = rstd::move(next);
        return Ok(empty{});
    }

    void disconnect() {
        drag_phase.disconnect();
        value_change_finished.disconnect();
    }
};
}
