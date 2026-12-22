# Layout in Compose and TSX

Put a size or padding on the component's **modifier**, a rule for siblings
on the **container**, and an exception for one child on the **item**.
Both languages use the same native layouts. Lengths use logical units.

## How layout works

1. A parent gives each child a minimum and an optional maximum on each axis.
   Equal bounds require an exact size. An absent maximum leaves the axis unbounded.
2. Modifiers pass constraints inward. The child measures its content and
   returns a size through the same boundaries in reverse order.
3. The parent places the measured children in its available space. Alignment
   and spacing determine where each child goes.

## Reserve space for a title

```tsx
import { Row, RowItem, Stack, Text, modifier, type Element } from "vui"

function Title({ icon, text, mark }: {
    icon: Element, text: string, mark?: Element
}) {
    return <Row modifier={modifier().width("fill").padding(8)} gap={8} align="center">
        <Stack modifier={modifier().width(16)}>{icon}</Stack>
        <RowItem weight={1}>
            <Text wrap={false} maxLines={1} overflow="ellipsis">{text}</Text>
        </RowItem>
        <Stack modifier={modifier().width(16)}>{mark}</Stack>
    </Row>
}
```

In C++ the parent can make the same decision for any title element.

```cpp
import vui.compose;
namespace cx = vui::compose;

auto title_row(cx::Element icon, cx::Element title, cx::Element mark) -> cx::Element {
    return cx::row({
        .modifier = cx::Modifier{}.width(cx::Fill).padding(8),
        .gap = 8,
        .align = cx::Align::Center,
    }, {
        cx::stack({.modifier = cx::Modifier{}.width(16)}, {icon}),
        cx::row_item({.weight = 1}, title),
        cx::stack({.modifier = cx::Modifier{}.width(16)}, {mark}),
    });
}
```

For a 300-wide row, padding takes 16, two gaps take 16, and the two slots
take 32. The title gets 236. Keeping the last slot even when the mark is
absent avoids a change in width on selection.

## Choose a topic

- [Modifiers and sizing](modifiers.md) — Set bounds, order padding and forward a modifier to a component root.
- [Row, Column and Stack](containers.md) — Share space, align children and preserve identity during reordering.
- [Responsive layouts](responsive.md) — Choose a layout from the constraints available to a component.
- [Scrolling and popups](scrolling.md) — Size a menu to its contents and bound its viewport.
- [Custom layouts](custom-layouts.md) — Query, measure and place children in a native strategy.
- [Static JSX hosts](static-jsx.md) — Use the same container algorithms with a host-owned tree.
- [Layout inspection](layout-inspection.md) — Trace a size back to a constraint, query or weight allocation.
