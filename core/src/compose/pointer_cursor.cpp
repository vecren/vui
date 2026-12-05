module vui.compose;
import :pointer_cursor;
import :behavior;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Weak;

namespace vui::compose {
namespace {
struct PointerCursorBehavior {
    using State = PointerCursors;
    PointerCursors cursors;

    auto create() const -> State { return {}; }
    auto update(State &state, BehaviorContext &context) const -> ComposeResult<empty> {
        if (state == cursors)
            return Ok(empty {});
        auto result = context.session().input().set_pointer_cursors(context.target(), cursors);
        if (result.is_err()) {
            auto error = ComposeError(ComposeStage::Effect);
            error.input = Some(result.unwrap_err());
            return Err(error);
        }
        state = cursors;
        return Ok(empty {});
    }
    auto attach(State &, BehaviorContext &context, Weak<State>) const -> EffectLease {
        return EffectLease([&session = context.session(), target = context.target()] {
            (void)session.input().set_pointer_cursors(target, {});
        });
    }
};
}

auto with_pointer_cursors(Element element, PointerCursors cursors) -> Element {
    return rstd::move(element).behavior(Key { "vui.pointer-cursors"_str }, PointerCursorBehavior { cursors });
}
} // namespace vui::compose
