export module vui.compose:slider;
import vui.controls;
import :element;
import :runtime;
import :callables;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::compose {
struct SliderInteractionCallbacks {
    OptionalAction<void(SliderDragPhase)> drag_phase;
    OptionalAction<void()> value_change_finished;
    OptionalAction<void(Scalar)> drag_started;

    auto clone() const -> SliderInteractionCallbacks {
        return *this;
    }
};

using SliderChangeAction = Action<ComposeResult<empty>(Scalar)>;

// Track and thumb are decorative slots, each with one native root.
// Keep input, focus, and accessibility actions on the slider itself.
// The value initializes the slider and is applied again when changed by the caller.
auto slider(Element track, Element thumb, Scalar value, SliderChangeAction changed,
            SliderOptions options, ref<str> label, SliderInteractionCallbacks interaction,
            rstd::source_location source = rstd::source_location::current()) -> Element;

inline auto slider(Element track, Element thumb, Scalar value, SliderChangeAction changed,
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
        const bool observe_drag = next.drag_phase || next.drag_started;
        if (observe_drag && !drag_phase.alive()) {
            auto connected = SliderControl::on_drag_phase(ui, id, [receiver, &ui, id](SliderDragPhase phase) {
                if (auto live = receiver.upgrade()) {
                    auto signal = live->get()->signal.upgrade();
                    if (!signal || signal->get()->closed)
                        return;
                    const auto &callbacks = live->get()->interaction.callbacks;
                    if (phase == SliderDragPhase::Started && callbacks.drag_started) {
                        if (auto status = SliderControl::status(ui, id))
                            if (auto ratio = status->drag_ratio())
                                (*callbacks.drag_started)(*ratio);
                    }
                    if (!signal->get()->closed && callbacks.drag_phase)
                        (*callbacks.drag_phase)(phase);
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
        if (phase.alive() || !observe_drag)
            drag_phase = rstd::move(phase);
        if (finished.alive() || !next.value_change_finished)
            value_change_finished = rstd::move(finished);
        callbacks = rstd::move(next);
        return Ok(empty {});
    }

    void disconnect() {
        drag_phase.disconnect();
        value_change_finished.disconnect();
    }
};
}
