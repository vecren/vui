export module vui.compose:indication;
import :controls;
import :types;
import :modifier.value;
using namespace rstd::prelude;

export namespace vui::compose {
// Paint the background of a custom button at the button's own modifier bounds.
auto button_background(ButtonStyle style, Serial press_duration_ns) -> Modifier;
struct InteractionLayer {
    Color hovered, pressed;
    Scalar radius {};
    Serial press_duration_ns {};
    OptionalNodeRef press_source;
    friend auto operator==(const InteractionLayer &, const InteractionLayer &) -> bool = default;
};
// Tint the complete control without changing its hit targets or semantics.
auto interaction_layer(InteractionLayer style) -> Modifier;
}
