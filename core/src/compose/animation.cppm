export module vui.compose:animation;
import :compiler;
import :lifecycle;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
[[vui::compose]]
inline auto animation_scope() -> Rc<AnimationScope> {
    auto memory = remember<Rc<AnimationScope>>([] {
        return AnimationScope::create(compiler::context()->session().document(), false);
    });
    auto owner = require(memory.get())->clone();
    effect({}, [owner](CommittedContext &) mutable -> ComposeResult<EffectLease> {
        auto activated = owner.get()->activate();
        if (activated.is_err())
            return Err(ComposeError(ComposeStage::Effect, activated.unwrap_err().ui));
        return Ok(EffectLease([owner]() mutable { owner.get()->close(); }));
    });
    return owner;
}
} // namespace vui::compose
