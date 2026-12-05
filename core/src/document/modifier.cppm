export module vui:document.modifier;
import :modifier.protocol;
import :binding.scope;
import :paint.layer;
using namespace rstd::prelude;

namespace vui {
struct DocumentModifier {
    NodeStateKey role;
    BindingGuard binding;
    Box<ModifierReceiver> receiver;
    Size desired, content_desired, measured;
    Transform local_to_node;
    LayoutPlacement content_placement;
    Clip content_clip;
    bool input_position {}, observe_layout {};
    Option<GraphicsLayerProperties> graphics_layer;
    auto graphics_mapping() const -> Transform {
        return graphics_layer && binding.alive() && graphics_layer->transform != Transform {}
                   ? local_to_node * graphics_layer->transform * local_to_node.inverse().unwrap()
                   : Transform {};
    }
};
}
