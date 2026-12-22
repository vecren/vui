# Responsive layouts

For a title that should grow between two icons, use a
[weighted item](containers.md#weights-and-spacing). When the available
width changes which elements belong side by side, use `WithConstraints`.
It receives the bounds at its own position in the tree, so the same component
can adapt to a narrow sidebar and a wide main panel.

## Choose a branch

These examples place two panels side by side when the parent offers a
finite width of at least 600 logical units. This component chooses a
column on an unbounded axis as well as in a narrow panel.

```tsx
import { Column, Row, WithConstraints, type Element } from "vui"

function Panels({ left, right }: { left: Element, right: Element }) {
    return <WithConstraints>
        {({ maxWidth }) => maxWidth !== undefined && maxWidth >= 600
            ? <Row gap={12}>{left}{right}</Row>
            : <Column gap={12}>{left}{right}</Column>}
    </WithConstraints>
}
```

```cpp
import vui.compose;
namespace cx = vui::compose;

auto panels(cx::Element left, cx::Element right) -> cx::Element {
    return cx::with_constraints(cx::Key { 1 },
        [left, right](cx::CompositionContext &, vui::LayoutConstraints limits) {
            if (limits.max_width && *limits.max_width >= 600)
                return cx::row({.gap = 12}, {left, right});
            return cx::column({.gap = 12}, {left, right});
        });
}
```

## Read the bounds

| Bound | TSX | C++ |
| --- | --- | --- |
| Minimum width and height | `minWidth`, `minHeight` | `min_width`, `min_height` |
| Maximum width and height | `maxWidth`, `maxHeight` | `max_width`, `max_height` |
| Unbounded maximum | Missing property | Empty option |

The callback runs during normal measurement and can run again when the
bounds change. Capture deferred C++ inputs by value. Keep state that must
survive a change of container above the branch.

Apply padding outside the callback to make the breakpoint depend on the
remaining content width. For example, a 620-wide panel with 16 units of
padding on each side offers 588 units and selects the column.

Put a `max-content` request inside the selected branch. An intrinsic query
on `WithConstraints` cannot select content that depends on normal measurement.
