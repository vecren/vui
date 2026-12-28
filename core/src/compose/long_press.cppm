export module vui.compose:long_press;
import :element;
import :modifier.node;
import :types;
import :callables;
using namespace rstd::prelude;

export namespace vui::compose {
enum class LongPressSource { Pointer,
                             Keyboard,
                             Accessibility };
struct LongPressEvent {
    UiId target;
    PointerKey pointer;
    PointerKind kind {};
    // Position and modifiers at the start of the press.
    Point position;
    Modifiers modifiers;
    LongPressSource source {};
    Option<vui::Key> key;
};
struct LongPressOptions {
    // Zero uses the platform timeout.
    Serial delay_ns {};
    Scalar slop { 8 };
    bool haptic_feedback_enabled { true };
    friend auto operator==(const LongPressOptions &, const LongPressOptions &) -> bool = default;
};
using LongPressAction = Action<void(const LongPressEvent &)>;
// Recognize a stationary touch on the target, yielding to scrolling until the timeout.
auto bind_touch_hold(BehaviorContext &context, LongPressAction action) -> ComposeResult<EffectLease>;
// Attaches to a button or pressable. A recognized hold consumes its pointer click.
auto on_long_press(Element button, LongPressAction action, LongPressOptions options = {}) -> Element;
template <class F>
auto on_long_press(Element button, [[clang::annotate("vui.compose.deferred.v2")]] F action,
                   LongPressOptions options = {}) -> Element {
    return on_long_press(rstd::move(button),
                         LongPressAction([action = rstd::move(action)](const LongPressEvent &event) mutable {
                             if constexpr (requires { action(event); })
                                 action(event);
                             else
                                 action();
                         }),
                         options);
}
} // namespace vui::compose
