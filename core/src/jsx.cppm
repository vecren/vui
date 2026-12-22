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
    export const RowItem = native("RowItem"), ColumnItem = native("ColumnItem"), StackItem = native("StackItem")
    export const Text = native("Text")
    export function loose(value) { return Object.freeze({ loose: value }) }
    function snapshot(value) {
        if (!value || typeof value !== "object") return value
        if (Array.isArray(value)) throw new TypeError("Expected a modifier record")
        return Object.freeze({ ...value })
    }
    function sizeSpec(spec) {
        if (!spec || typeof spec !== "object" || Array.isArray(spec)) throw new TypeError("Expected a size record")
        const copy = { ...spec }
        copy.width = snapshot(copy.width)
        copy.height = snapshot(copy.height)
        return Object.freeze(copy)
    }
    function chain(ops) {
        function append(...entry) { return chain([...ops, Object.freeze(entry)]) }
        return Object.freeze({
            ops: Object.freeze(ops),
            then: inner => chain([...ops, ...inner.ops]),
            width: axis => append("width", snapshot(axis)),
            height: axis => append("height", snapshot(axis)),
            size: spec => append("size", sizeSpec(spec)),
            padding: value => append("padding", snapshot(value)),
            background: (rgb, radius = 0) => append("background", rgb, radius),
            clip: value => append("clip", value),
            border: (width, rgb, radius = 0) => append("border", width, rgb, radius),
            opacity: alpha => append("opacity", alpha),
            shadow: options => append("shadow", snapshot(options)),
            animateContentSize: () => append("animateContentSize")
        })
    }
    export function modifier() { return chain([]) }
)JS"_str;
}
