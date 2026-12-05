module vui.compose;
import :pointer_cursor;
import :behavior;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Weak;

namespace vui::compose {
namespace {
struct PointerCursorBehavior {
    struct Node {
        PointerCursors cursors;

        auto attach(BehaviorContext &context, Weak<Node>) -> ComposeResult<EffectLease> {
            return Ok(EffectLease([&session = context.session(), target = context.target()] {
                (void)session.input().set_pointer_cursors(target, {});
            }));
        }
    };
    PointerCursors cursors;

    auto create() const -> ComposeResult<Node> { return Ok(Node {}); }
    auto update(Node &node, BehaviorContext &context) const -> ComposeResult<ModifierChange> {
        if (node.cursors == cursors)
            return Ok(ModifierChange::None);
        auto result = context.session().input().set_pointer_cursors(context.target(), cursors);
        if (result.is_err()) {
            auto error = ComposeError(ComposeStage::Effect);
            error.input = Some(result.unwrap_err());
            return Err(error);
        }
        node.cursors = cursors;
        return Ok(ModifierChange::None);
    }
};
}

auto with_pointer_cursors(Element element, PointerCursors cursors) -> Element {
    return rstd::move(element).behavior(Key { "vui.pointer-cursors"_str }, PointerCursorBehavior { cursors });
}
} // namespace vui::compose
