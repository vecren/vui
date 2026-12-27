export module vui.jsx;
import rstd;

using namespace rstd::literals;

export namespace vui::jsx {
inline constexpr auto runtime_name = "vui/jsx-runtime"_str;
inline constexpr auto runtime = R"JS(
    const tags = new WeakMap()
    export function native(name, token, onDeclare) {
        const component = props => jsx(component, props, 0)
        tags.set(component, { name, token, onDeclare })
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
        if (native?.token !== undefined) element.token = native.token
        if (native?.onDeclare !== undefined) native.onDeclare(element.props)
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
            interactionLayer: options => append("interactionLayer", snapshot(options)),
            animateContentSize: () => append("animateContentSize")
        })
    }
    export function modifier() { return chain([]) }

    // Static JSX consumers have no mounted native view to bind a modifier to.
    export function visitModifier(value, visit) {
        for (const [name, ...args] of value.ops) visit(name, ...args)
    }
    export function itemWeight(weight) {
        if (typeof weight === "number") return { value: weight, fill: true }
        if (!weight || Object.keys(weight).length !== 1 || typeof weight.loose !== "number")
            throw new TypeError("Expected a number or loose(weight)")
        return { value: weight.loose, fill: false }
    }
)JS"_str;
}
