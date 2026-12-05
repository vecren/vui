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
        SequenceId sequence;
        Option<Serial> deadline;
    };

    LongPressAction action;
    LongPressOptions options;
    UiSession *session{};
    UiId target;
    Weak<ButtonLongPress> receiver;
    ParticipantRegistration participant;
    MotionRegistration timer;
    Option<Press> press;

    auto matches(PointerKey pointer, SequenceId sequence) const -> bool {
        return press && press->event.pointer == pointer && press->sequence == sequence;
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

    auto observe(InputContext &context, const InputPacket &packet) -> InputDecision {
        const auto &input = packet.input;
        const auto pointer = context.pointer();
        const bool primary = input.pointer_kind == PointerKind::Touch || input.button == PointerButton::Primary;
        if (input.type == EventType::PointerDown) {
            if (matches(pointer, input.sequence))
                return {};
            if (!primary || press || session->motion().request(timer.id).is_err())
                return InputDecision::reject();
            press = Some(Press{{target, pointer, input.pointer_kind, input.position, input.modifiers}, input.sequence});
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
        if (press && press->event.pointer == context.pointer())
            cancel_press();
    }

    auto claim(PointerKey pointer, SequenceId sequence) -> bool {
        if (!matches(pointer, sequence) || !participant.binding.alive())
            return false;
        auto event = press->event;
        press = None();
        auto &input = session->input();
        const auto *button = session->document().state<ButtonState>(target);
        if (!button || !button->pointer_activation_pending(pointer) || !input.pointer_available(target) ||
            !input.arena().can_capture(pointer))
            return false;
        bool active{};
        for (const auto &contact : input.contacts())
            if (contact.key == pointer && contact.sequence == sequence && contact.active) {
                active = true;
                break;
            }
        if (!active ||
            input.transfer_input(participant.id, slice<PointerKey>::from_raw_parts(&pointer, usize(1))).is_err())
            return false;
        if (input.captured(pointer.pointer, pointer.device) == Some(UiId(target))) {
            if (auto *button = session->document().state<ButtonState>(target))
                button->suppress_pointer_click(pointer);
            if (participant.binding.alive())
                action(event);
        }
        return true;
    }

    auto sample(MotionContext &context, FrameTiming timing) -> Result<MotionStatus, MotionError> {
        if (!press)
            return Ok(MotionStatus::Idle);
        const auto now = timing.now_ns;
        if (!press->deadline)
            press->deadline = Some(now + rstd::min(options.delay_ns, ~Serial{} - now));
        if (now < *press->deadline) {
            auto tick = context.request_tick(*press->deadline);
            if (tick.is_err())
                return Err(tick.unwrap_err());
            return Ok(MotionStatus::Running);
        }
        auto queued = session->defer_after_input(
            [receiver = receiver.clone(), pointer = press->event.pointer, sequence = press->sequence] {
                auto state = receiver.upgrade();
                return state && state->get()->claim(pointer, sequence);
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
        if (!options.delay_ns || !finite(options.slop) || options.slop < 0)
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
        return Ok(empty{});
    }
    void update(State &state, BehaviorContext &) const {
        if (state.options != options)
            state.cancel_press();
        state.options = options;
        state.action = action;
    }
    auto attach(State &state, BehaviorContext &context, Weak<State> receiver) const -> ComposeResult<EffectLease> {
        if (!context.document().state<ButtonState>(context.target()))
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
        state.session = &session;
        state.target = context.target();
        state.receiver = rstd::move(receiver);
        state.participant = participant.unwrap();
        state.timer = timer.unwrap();
        return Ok(EffectLease([participant = state.participant.binding.guard(), timer = state.timer.binding.guard()] {
            participant.disconnect();
            timer.disconnect();
        }));
    }
};
} // namespace

auto on_long_press(Element button, LongPressAction action, LongPressOptions options) -> Element {
    return rstd::move(button).behavior(Key{"vui.long-press"_str}, LongPressBehavior{rstd::move(action), options});
}
} // namespace vui::compose
