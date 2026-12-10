module vui.compose;
import :modifier.graphics_layer;
import :modifier.node;

using namespace rstd::prelude;
using rstd::rc::Weak;

namespace vui::compose::detail {
using LayerSource = state::Value<GraphicsLayerProperties>;

struct GraphicsLayerElement {
    struct Node {
        static constexpr bool auto_invalidate = false;
        static constexpr bool observes_layout = true;
        GraphicsLayerProperties properties;
        Option<LayerSource> source;
        Option<StateBinding<GraphicsLayerProperties>> binding;
        bool attached {};

        auto install(BehaviorContext &context, GraphicsLayerProperties value) -> ComposeResult<empty> {
            auto result = context.document().set_modifier_graphics_layer(context.target(), context.role(), value);
            if (result.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(result.unwrap_err())));
            return Ok(empty {});
        }
        auto watch(BehaviorContext &context, const LayerSource &next) -> ComposeResult<empty> {
            auto &document = context.document();
            const auto target = context.target();
            const auto role = context.role();
            auto mounted = document.mount_state(target);
            if (mounted.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(mounted.unwrap_err())));
            auto watched = context.session().state_bindings().watch(
                next,
                [target, role, generation = mounted->generation](StateUpdateContext &update,
                                                                 const GraphicsLayerProperties &value)
                    -> Result<empty, UiError> {
                    auto &document = update.document();
                    const auto mount = document.mount_state(target);
                    if (!mount || !mount->mounted || mount->generation != generation)
                        return Ok(empty {});
                    return document.set_modifier_graphics_layer(target, role, value);
                });
            if (watched.is_err()) {
                auto error = watched.unwrap_err();
                auto failure = ComposeError(ComposeStage::Effect, error.ui);
                failure.state = error.state;
                return Err(rstd::move(failure));
            }
            binding = Some(watched.unwrap());
            return Ok(empty {});
        }
        auto attach(BehaviorContext &context, Weak<Node> weak) -> ComposeResult<EffectLease> {
            auto configured = install(context, properties);
            if (configured.is_err())
                return Err(configured.unwrap_err());
            if (source) {
                auto connected = watch(context, *source);
                if (connected.is_err())
                    return Err(connected.unwrap_err());
            }
            attached = true;
            return Ok(EffectLease([weak = rstd::move(weak)] {
                if (auto live = weak.upgrade()) {
                    live->get()->attached = false;
                    live->get()->binding = None();
                }
            }));
        }
    };

    GraphicsLayerProperties properties;
    Option<LayerSource> source;

    auto eq(const GraphicsLayerElement &other) const noexcept -> bool {
        return source ? other.source && source->id() == other.source->id() : !other.source && properties == other.properties;
    }
    auto ne(const GraphicsLayerElement &other) const noexcept -> bool { return !eq(other); }
    auto create() const -> ComposeResult<Node> {
        if (!properties.valid())
            return Err(ComposeError(ComposeStage::Prepare, Some(UiError::InvalidValue)));
        return Ok(Node { properties, source ? Some(LayerSource(*source)) : None<LayerSource>() });
    }
    auto update(Node &node, BehaviorContext &context) const -> ComposeResult<empty> {
        if (!properties.valid())
            return Err(ComposeError(ComposeStage::Effect, Some(UiError::InvalidValue)));
        if (node.attached) {
            auto result = source ? node.watch(context, *source) : node.install(context, properties);
            if (result.is_err())
                return result;
            if (!source)
                node.binding = None();
        }
        node.properties = properties;
        node.source = source ? Some(LayerSource(*source)) : None<LayerSource>();
        return Ok(empty {});
    }
};
} // namespace vui::compose::detail

namespace vui::compose {
auto graphics_layer(GraphicsLayerProperties properties) -> BehaviorDeclaration {
    return BehaviorDeclaration(detail::GraphicsLayerElement { properties });
}
auto graphics_layer(state::Value<GraphicsLayerProperties> properties) -> BehaviorDeclaration {
    return BehaviorDeclaration(detail::GraphicsLayerElement { {}, Some(rstd::move(properties)) });
}
}
