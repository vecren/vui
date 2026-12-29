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
    export const FlowRow = native("FlowRow"), FlowColumn = native("FlowColumn"), Grid = native("Grid")
    export const RowItem = native("RowItem"), ColumnItem = native("ColumnItem"), StackItem = native("StackItem")
    export const Text = native("Text")
    export function loose(value) { return Object.freeze({ loose: value }) }
    export function columnWidths(available, columns, gap = 0) {
        const valid = n => Number.isFinite(n) && n >= 0
        if (!valid(available) || !valid(gap)) throw new RangeError("Invalid column space")
        const optional = []
        let fixed = 0, minimum = 0
        const widths = columns.map((c, i) => {
            if (valid(c)) {
                fixed += c
                return c
            }
            if (!c || !valid(c.min) || (c.max !== undefined && (!valid(c.max) || c.max < c.min)) ||
                (c.weight !== undefined && (!Number.isFinite(c.weight) || c.weight <= 0)))
                throw new RangeError("Invalid column size")
            if (c.collapse !== undefined) {
                if (!valid(c.collapse)) throw new RangeError("Invalid collapse order")
                optional.push(i)
            }
            minimum += c.min
            return c.min
        })
        let count = widths.length
        const room = () => available - fixed - Math.max(0, count - 1) * gap
        optional.sort((a, b) => columns[a].collapse - columns[b].collapse || a - b)
        for (const i of optional) {
            if (room() >= minimum) break
            minimum -= widths[i]
            widths[i] = null
            count--
        }
        let active = []
        for (let i = 0; i < widths.length; ++i)
            if (widths[i] !== null && typeof columns[i] !== "number") active.push(i)
        if (minimum > room()) {
            const scale = minimum > 0 ? Math.max(0, room()) / minimum : 0
            for (const i of active) widths[i] *= scale
            return widths
        }
        let extra = room() - minimum
        while (extra > 0 && active.length) {
            const unit = extra / active.reduce((sum, i) => sum + (columns[i].weight ?? 1), 0)
            const next = []
            let unused = 0
            for (const i of active) {
                const c = columns[i]
                const width = widths[i] + unit * (c.weight ?? 1)
                if (c.max !== undefined && width >= c.max) {
                    unused += width - c.max
                    widths[i] = c.max
                } else {
                    widths[i] = width
                    next.push(i)
                }
            }
            extra = unused
            active = next
        }
        return widths
    }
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
