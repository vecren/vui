export module vui.compose:modifier.parent_data;
import :modifier.element;
import :types;
import vui;
using namespace rstd::prelude;

namespace vui::compose::detail {
struct ParentDataElement {
    struct Node {};
    ParentData data;

    auto create() const -> ComposeResult<Node> { return Ok(Node {}); }
    auto update(Node &, BehaviorContext &) const -> ComposeResult<empty> { return Ok(empty {}); }
    auto operator==(const ParentDataElement &) const -> bool = default;
    void modify_parent_data(ParentData &target) const { target.merge(data); }
};
}

export namespace vui::compose {
template <class T>
auto parent_data(const ParentDataKey<T> &key, T value) -> BehaviorDeclaration {
    ParentData data;
    data.set(key, rstd::move(value));
    return BehaviorDeclaration(detail::ParentDataElement { rstd::move(data) });
}
}
