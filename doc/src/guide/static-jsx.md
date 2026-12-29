# Layout for static JSX hosts

An editor can evaluate JSX into a tree and compute a preview without mounting
Vui controls. The host owns the tree, measures leaves such as text and stores
the resulting rectangles. Vui supplies the JSX runtime and the same row,
column, wrapping, grid and stack algorithms used by [Compose and TSX](layout.md).

## Load the JSX modules

Import `vui.jsx` in C++. Set the compiler's JSX runtime to
`vui::jsx::runtime_name` and serve these JavaScript sources through the host's
module loader.

| Module specifier | C++ source constant |
| --- | --- |
| `vui/jsx-runtime` | `vui::jsx::runtime` |
| `vui` | `vui::jsx::layout` |

The runtime creates element descriptions. A built-in element has a string
type such as `"Row"`. A function component keeps its function as the type,
so the host decides which components to evaluate and how to traverse their
children. Read an explicit key from `element.key`. The runtime removes it
from `element.props`.

## Translate modifiers and item weights

The following adapter runs in the static host. Its direct mapping of `vui`
to the layout source exposes `visitModifier` and `itemWeight`. The standard
mounted TSX application module does not export these helpers.

```js
import { visitModifier, itemWeight } from "vui"

function readModifier(props, append) {
    if (props.modifier !== undefined) {
        visitModifier(props.modifier, (name, ...args) => append(name, ...args))
    }
}

function readWeight(props) {
    if (props.weight === undefined) return
    const { value, fill } = itemWeight(props.weight)
    if (!Number.isFinite(value) || value <= 0) throw new RangeError("Invalid weight")
    return { value, fill }
}
```

Keep the operations in visitor order, from outermost to innermost. For
example, `modifier().padding(8).width(100)` visits padding first. With
enough space the outer width is 116 logical units. Have `append` reject
operations the host cannot represent.

For a `RowItem`, write the result to `row_child_weight` and
`row_child_weight_fill` in the direct child's `vui::ParentData`. Use
`column_child_weight` and `column_child_weight_fill` for a `ColumnItem`.
Leave both keys unset when the weight is absent. A weight of `2` requires
the child to fill its allocated share. With `loose(2)` the same share is
an upper bound.

## Wrap rows and columns

Use `LayoutKind::Row` for `FlowRow` and `Grid`, or `LayoutKind::Column`
for `FlowColumn`. Set `container.linear.flow` to `Some(vui::FlowOptions {
line_gap, max_items })`. Resolve an omitted `rowGap` or `columnGap`
to `gap`. Zero means no count limit in C++. Grid uses a positive
`min_column_width`, no count limit and start arrangement. Only Grid
rejects item weights.

Keep the successful `FlowMeasurement` with this occurrence until the
next measurement. Probes and intrinsic queries must leave it untouched.
The optional `report_line(const vui::FlowLine &, unsigned columns)`
context method receives each line at placement. `columns` is zero
outside Grid. `first` is inclusive and `end` is exclusive in the list
of participating children. `offset` and `cross` locate the line along
the cross axis. `main` records occupied length including fixed gaps.
Static hosts own overflow clipping.

## Measure and place children

Import `vui` and configure a `vui::ContainerLayout` for the parent. Pass
the constraints inside its padding to `measure_children`. For a container
that takes its measured size, the body of a host layout function can use
the following sequence.

```cpp
vui::FlowMeasurement lines;
auto measured = container.measure_children(ctx, inner, publish ? &lines : nullptr);
if (!measured)
    return Err(measured.unwrap_err());
if (publish) {
    auto placed = container.arrange_children(ctx, *measured, &lines);
    if (!placed)
        return Err(placed.unwrap_err());
}
return measured;
```

Both calls use the host's context. Keep child order and parent data stable
between them.

| Context methods | Host responsibility |
| --- | --- |
| `child_count()`, `child_parent_data(i)`, `child_parent_data(i, key)` | Expose the children, their parent data and a pointer to a requested value, or null if absent. |
| `intrinsic_axis()`, `measuring_intrinsics()` | Identify the current intrinsic query, if any. |
| `measure_child(i, limits)`, `probe_child(i, limits)` | Return a size or layout error. Retain the final measured size for placement. Keep probes separate. |
| `desired_child(i)` | Return the retained size without measuring again. |
| `arrange_child(i, rect)` | Store the rectangle relative to the content origin and report any error. |

Skip placement during intrinsic queries and probes. They must leave published
geometry intact. When converting content coordinates to parent coordinates,
add the padding offset once.
