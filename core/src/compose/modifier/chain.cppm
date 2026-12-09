module vui.compose:modifier.chain;
import :runtime;
import :types;
import vui;

using namespace rstd::prelude;
using rstd::rc::Rc;

namespace vui::compose::detail {
struct ModifierChainMatch {
    usize prefix;
    Vec<Option<usize>> suffix;

    auto previous(usize index) const -> Option<usize> {
        if (index < prefix)
            return Some(index);
        index -= prefix;
        return index < suffix.len() ? suffix[index] : None<usize>();
    }
};

auto match_modifier_chain(const Vec<Rc<AttachedBehaviorSlot>> &before, const Vec<BehaviorDeclaration> &after)
    -> ModifierChainMatch;
}
