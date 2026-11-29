export module vui.compose:animation;
import :lifecycle;
using namespace rstd::prelude;

export namespace vui::compose {
[[clang::annotate("vui.compose.hook.v2")]]
inline auto animation_scope(CallSite site = {}) -> rstd::rc::Rc<AnimationScope> {
    auto *scope = compiler::context(site);
    auto saved = scope->remember<rstd::rc::Rc<AnimationScope>>(
        scope->slot(site.id), [&]() -> ComposeResult<rstd::rc::Rc<AnimationScope>> {
            return Ok(AnimationScope::create(scope->session().document(), false));
        });
    auto memory = require(rstd::move(saved), site.source);
    auto owner = require(memory.get(), site.source)->clone();
    auto registered = scope->effect(
        scope->slot(site.id), {},
        [owner](CommittedContext &) mutable -> ComposeResult<EffectLease> {
            auto activated = owner.get()->activate();
            if (activated.is_err())
                return Err(ComposeError(ComposeStage::Effect, activated.unwrap_err().ui));
            return Ok(EffectLease([owner]() mutable { owner.get()->close(); }));
        },
        site.source);
    require(rstd::move(registered), site.source);
    return owner;
}
} // namespace vui::compose
