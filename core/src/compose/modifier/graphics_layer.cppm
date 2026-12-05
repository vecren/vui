export module vui.compose:modifier.graphics_layer;
import :modifier.element;

export namespace vui::compose {
auto graphics_layer(GraphicsLayerProperties properties = {}) -> BehaviorDeclaration;
auto graphics_layer(state::Value<GraphicsLayerProperties> properties) -> BehaviorDeclaration;
}
