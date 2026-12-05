module vui.compose;
import :long_press;
import vui.controls;
import :behavior;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Weak;

namespace vui::compose {
namespace {
struct ButtonLongPress {
    struct Press {
        LongPressEvent event;
        SequenceId sequence{};
        Serial ticket{}, delay_ns{};
        Option<Serial> deadline;
    };

    LongPressAction action;
    LongPressOptions options;
    UiSession *session{};
    UiId target;
    Weak<ButtonLongPress> receiver;
    ParticipantRegistration participant;
    MotionRegistration timer;
    Binding keyboard, semantics;
    Option<Press> press;
    Serial ticket{};

    auto matches(PointerKey pointer, SequenceId sequence) const -> bool {
        return press && press->event.source == LongPressSource::Pointer && press->event.pointer == pointer &&
               press->sequence == sequence;
    }

    auto outside_slop(Point position) const -> bool {
        const auto dx = position.x - press->event.position.x;
        const auto dy = position.y - press->event.position.y;
        return dx * dx + dy * dy > options.slop * options.slop;
    }

    void cancel_press() {
        if (!press)
            return;
        press = None();
        (void)session->motion().request(timer.id);
    }

    auto begin(LongPressEvent event, SequenceId sequence = {}) -> bool {
        if (session->motion().request(timer.id).is_err())
            return false;
        const auto delay = options.delay_ns ? options.delay_ns : session->input().long_press_timeout_ns();
        press = Some(Press{event, sequence, ++ticket, delay});
        return true;
    }

    auto observe(InputContext &context, const InputPacket &packet) -> InputDecision {
        const auto &input = packet.input;
        const auto pointer = context.pointer();
        const bool primary = input.pointer_kind == PointerKind::Touch || input.button == PointerButton::Primary;
        if (input.type == EventType::PointerDown) {
            if (matches(pointer, input.sequence))
                return {};
            if (!primary || press ||
                !begin({target, pointer, input.pointer_kind, input.position, input.modifiers}, input.sequence))
                return InputDecision::reject();
            return {};
        }
        if (!matches(pointer, input.sequence))
            return InputDecision::reject();
        bool cancelled = input.type == EventType::PointerCancel || (input.type == EventType::PointerUp && primary);
        if (input.type == EventType::PointerMove) {
            cancelled = input.history_lost || outside_slop(input.position);
            for (const auto &sample : input.history)
                cancelled |= outside_slop(sample.position);
        }
        if (!cancelled)
            return {};
        cancel_press();
        return InputDecision::reject();
    }

    void cancel(InputContext &context, CancelReason) {
        if (press && matches(context.pointer(), press->sequence))
            cancel_press();
    }

    void on_interaction(const ButtonInteraction &interaction) {
        using enum ButtonInteractionKind;
        if (interaction.kind == Press && interaction.key) {
            (void)begin({.target = target,
                         .modifiers = interaction.modifiers,
                         .source = LongPressSource::Keyboard,
                         .key = interaction.key});
        } else if ((interaction.kind == Release || interaction.kind == Cancel) && press &&
                   press->event.source == LongPressSource::Keyboard)
            cancel_press();
    }

    void on_semantics(EventContext &context, const RoutedEvent &event) {
        if (event.input.semantic_action != SemanticsAction::LongPress || context.default_prevented())
            return;
        const auto *button = session->document().state<ButtonState>(target);
        if (!button || !button->activation_enabled())
            return;
        context.prevent_default();
        context.stop_propagation();
        action({.target = target, .source = LongPressSource::Accessibility});
    }

    auto claim(Serial request) -> bool {
        if (!press || press->ticket != request || !participant.binding.alive())
            return false;
        const auto pending = press.take().unwrap();
        const auto &event = pending.event;
        auto *button = session->document().state<ButtonState>(target);
        if (event.source == LongPressSource::Keyboard) {
            if (!button || session->input().focused() != Some(UiId(target)) || !button->consume_key_click(*event.key))
                return false;
            action(event);
            return true;
        }
        const auto pointer = event.pointer;
        auto &input = session->input();
        if (!button || !button->pointer_activation_pending(pointer) || !input.pointer_available(target) ||
            !input.arena().can_capture(pointer))
            return false;
        bool active{};
        for (const auto &contact : input.contacts())
            if (contact.key == pointer && contact.sequence == pending.sequence && contact.active) {
                active = true;
                break;
            }
        if (!active ||
            input.transfer_input(participant.id, slice<PointerKey>::from_raw_parts(&pointer, usize(1))).is_err())
            return false;
        if (input.captured(pointer.pointer, pointer.device) == Some(UiId(target))) {
            if (auto *button = session->document().state<ButtonState>(target))
                button->suppress_pointer_click(pointer);
            if (participant.binding.alive()) {
                action(event);
                if (options.haptic_feedback_enabled)
                    (void)input.perform_haptic_feedback(HapticFeedback::LongPress);
            }
        }
        return true;
    }

    auto sample(MotionContext &context, FrameTiming timing) -> Result<MotionStatus, MotionError> {
        if (!press)
            return Ok(MotionStatus::Idle);
        const auto now = timing.now_ns;
        if (!press->deadline)
            press->deadline = Some(now + rstd::min(press->delay_ns, ~Serial{} - now));
        if (now < *press->deadline) {
            auto tick = context.request_tick(*press->deadline);
            if (tick.is_err())
                return Err(tick.unwrap_err());
            return Ok(MotionStatus::Running);
        }
        auto queued = session->defer_after_input([receiver = receiver.clone(), request = press->ticket] {
            auto state = receiver.upgrade();
            return state && state->get()->claim(request);
        });
        if (queued.is_err())
            press = None();
        return Ok(MotionStatus::Idle);
    }
};
} // namespace
} // namespace vui::compose

namespace rstd {
template <>
struct Impl<vui::InputParticipant, vui::compose::ButtonLongPress> : ImplBase<vui::compose::ButtonLongPress> {
    auto observe(vui::InputContext &context, const vui::InputPacket &packet) -> vui::InputDecision {
        return self().observe(context, packet);
    }
    void cancel(vui::InputContext &context, vui::CancelReason reason) { self().cancel(context, reason); }
};
template <> struct Impl<vui::MotionDriver, vui::compose::ButtonLongPress> : ImplBase<vui::compose::ButtonLongPress> {
    auto sample(vui::MotionContext &context, vui::FrameTiming timing) -> Result<vui::MotionStatus, vui::MotionError> {
        return self().sample(context, timing);
    }
};
} // namespace rstd

namespace vui::compose {
namespace {
struct LongPressBehavior {
    using State = ButtonLongPress;
    LongPressAction action;
    LongPressOptions options;

    auto create() const -> State { return {action, options}; }
    auto validate(const State &) const -> ComposeResult<empty> {
        if (!finite(options.slop) || options.slop < 0)
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
        return Ok(empty{});
    }
    auto update(State &state, BehaviorContext &context) const -> ComposeResult<empty> {
        if (state.options.delay_ns != options.delay_ns || state.options.slop != options.slop)
            state.cancel_press();
        state.options = options;
        state.action = action;
        if (state.semantics.alive()) {
            const auto *button = context.document().state<ButtonState>(context.target());
            auto result = context.session().semantics().set_long_press(context.target(), state.semantics.guard(),
                                                                       button && button->activation_enabled());
            if (result.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(result.unwrap_err())));
        }
        return Ok(empty{});
    }
    auto attach(State &state, BehaviorContext &context, Weak<State> receiver) const -> ComposeResult<EffectLease> {
        auto &document = context.document();
        auto *button = document.state<ButtonState>(context.target());
        if (!button)
            return Err(ComposeError(ComposeStage::Effect, Some(UiError::InvalidValue)));
        auto &session = context.session();
        auto participant = session.input().arena().bind(context.target(), receiver.clone());
        if (participant.is_err()) {
            ComposeError error(ComposeStage::Effect);
            error.input = Some(participant.unwrap_err());
            return Err(error);
        }
        auto timer = session.motion().bind(receiver.clone(), {.notify_end = false});
        if (timer.is_err()) {
            auto failure = timer.unwrap_err();
            auto cause = failure == MotionError::Limit       ? UiError::Limit
                         : failure == MotionError::Reentrant ? UiError::Routing
                                                             : UiError::Cancelled;
            return Err(ComposeError(ComposeStage::Effect, Some(UiError(cause))));
        }
        auto keyboard = button->on_interaction(document.bindings(),
                                               [weak = receiver.clone()](UiDocument &, const ButtonInteraction &event) {
                                                   if (auto state = weak.upgrade())
                                                       state->get()->on_interaction(event);
                                               });
        if (keyboard.is_err())
            return Err(ComposeError(ComposeStage::Effect, Some(UiError::Limit)));
        auto semantics = session.input().bind_on(
            context.target(), EventType::SemanticAction, receiver.clone(),
            [](State &state, EventContext &context, const RoutedEvent &event) { state.on_semantics(context, event); });
        if (semantics.is_err()) {
            ComposeError error(ComposeStage::Effect);
            error.input = Some(semantics.unwrap_err());
            return Err(error);
        }
        auto semantic_binding = semantics.unwrap();
        auto described = session.semantics().set_long_press(context.target(), semantic_binding.guard(),
                                                            button->activation_enabled());
        if (described.is_err())
            return Err(ComposeError(ComposeStage::Effect, Some(described.unwrap_err())));
        state.session = &session;
        state.target = context.target();
        state.receiver = rstd::move(receiver);
        state.participant = participant.unwrap();
        state.timer = timer.unwrap();
        state.keyboard = keyboard.unwrap();
        state.semantics = rstd::move(semantic_binding);
        return Ok(EffectLease([participant = state.participant.binding.guard(), timer = state.timer.binding.guard(),
                               keyboard = state.keyboard.guard(), semantics = state.semantics.guard()] {
            participant.disconnect();
            timer.disconnect();
            keyboard.disconnect();
            semantics.disconnect();
        }));
    }
};
} // namespace

auto on_long_press(Element button, LongPressAction action, LongPressOptions options) -> Element {
    return rstd::move(button).behavior(Key{"vui.long-press"_str}, LongPressBehavior{rstd::move(action), options});
}
} // namespace vui::compose
