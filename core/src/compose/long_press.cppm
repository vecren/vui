export module vui.compose:long_press;
import :element;
import :callables;
using namespace rstd::prelude;

export namespace vui::compose {
struct LongPressEvent {
    UiId target;
    PointerKey pointer;
    PointerKind kind;
    // Position and modifiers at the start of the press.
    Point position;
    Modifiers modifiers;
};
struct LongPressOptions {
    Serial delay_ns{500'000'000};
    Scalar slop{8};
    friend auto operator==(const LongPressOptions &, const LongPressOptions &) -> bool = default;
};
using LongPressAction = Action<void(const LongPressEvent &)>;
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
