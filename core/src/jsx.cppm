export module vui.jsx;
import rstd;

using namespace rstd::literals;

export namespace vui::jsx {
inline constexpr auto runtime_name = "vui/jsx-runtime"_str;
inline constexpr auto runtime = R"JS(
    const tags = new WeakMap()
    export function native(name) {
        const component = props => jsx(name, props, 0)
        tags.set(component, name)
        return component
    }
    export function jsx(type, props, site) {
        const tag = tags.get(type) ?? type
        if (!Object.hasOwn(props, "key")) return { type: tag, props, site }
        const { key, ...values } = props
        return { type: tag, props: values, key, site }
    }
)JS"_str;

inline constexpr auto layout = R"JS(
    import { native } from "vui/jsx-runtime"
    export const Column = native("Column"), Row = native("Row"), Stack = native("Stack")
    export const Text = native("Text")
    function chain(ops) {
        return {
            ops,
            padding: value => chain([...ops, ["padding", value]]),
            background: value => chain([...ops, ["background", value]]),
            clip: value => chain([...ops, ["clip", value]])
        }
    }
    export function modifier() { return chain([]) }
)JS"_str;
}
