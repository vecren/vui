export module vui:node.state;
import :types;
using namespace rstd::prelude;

export namespace vui {
struct [[pmacro::derive("rstd::PartialEq", "rstd::Eq", "rstd::Hash")]] NodeStateKey {
    rstd::any::TypeId role { rstd::any::TypeId::of<void>() };
    Serial instance {};
    template <class T>
    static auto of() -> NodeStateKey { return { rstd::any::TypeId::of<T>() }; }
};
} // namespace vui
