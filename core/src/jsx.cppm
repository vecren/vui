export module vui.jsx;
import rstd;

using namespace rstd::literals;

export namespace vui::jsx {
inline constexpr auto runtime_name = "vui/jsx-runtime"_str;
inline constexpr auto runtime = R"JS(
    const tags = new WeakMap()
    export function native(name, annotate) {
        const component = props => jsx(component, props, 0)
        tags.set(component, { name, annotate })
        return component
    }
    export function jsx(type, props, site) {
        const native = tags.get(type)
        const element = { type: native?.name ?? type, props, site }
        if (Object.hasOwn(props, "key")) {
            const { key, ...values } = props
            element.key = key
            element.props = values
        }
        if (native?.annotate) native.annotate(element.props, site)
        return element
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
            background: (rgb, radius = 0) => chain([...ops, ["background", rgb, radius]]),
            clip: value => chain([...ops, ["clip", value]]),
            border: (width, rgb, radius = 0) => chain([...ops, ["border", width, rgb, radius]]),
            opacity: alpha => chain([...ops, ["opacity", alpha]]),
            shadow: options => chain([...ops, ["shadow", options]]),
            animateContentSize: () => chain([...ops, ["animateContentSize"]])
        }
    }
    export function modifier() { return chain([]) }
)JS"_str;
}
