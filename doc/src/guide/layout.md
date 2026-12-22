# Layout in Compose and TSX

Put a size or padding on the component's **modifier**, a rule for siblings
on the **container**, and an exception for one child on the **item**.
Both languages use the same native layouts. Lengths use logical units.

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

## Choose the boundary

A modifier chain runs from the outside in. Each sizing operation narrows
the constraints for everything to its right. `a.then(b)` puts `a` outside
`b`. With enough space and a minimum width of zero, the results follow.

| Chain after `modifier()` or `cx::Modifier{}` | Outer width | Content width |
| --- | ---: | ---: |
| `.width(100).padding(8)` | 100 | 84 |
| `.padding(8).width(100)` | 116 | 100 |
| `.width(100).width(60)` | 100 | 100 |

A background before padding covers the padding. A background after padding
covers just the inner area. To center a 60-wide child inside a 100-wide
box, give the Stack a width of 100, set its horizontal alignment to center
and give the child a width of 60.

| Width preference | C++ | TSX |
| --- | --- | --- |
| Measure within the available range | `cx::Auto` | `"auto"` |
| Request a length | `160` | `160` |
| Take the finite upper bound | `cx::Fill` | `"fill"` |
| Ask for the maximum intrinsic contribution first | `cx::MaxContent` | `"max-content"` |

Use the same preferences for height. Supply `min`, `max` and `prefer`
together to constrain a preference. Omitted preferences use automatic
measurement. The parent always wins. A preferred minimum of 160 inside
a maximum of 126 produces 126. Lengths must be finite and nonnegative,
and the local minimum must be at most the local maximum.

```tsx
modifier().width({ min: 160, max: 360, prefer: "max-content" }).height({ max: 240 })
```

```cpp
cx::Modifier{}.width({.min = 160, .max = 360, .prefer = cx::MaxContent})
              .height({.max = 240})
```

Use `size({width, height})` in TSX or `size(cx::SizeSpec{...})` in C++
to set both axes at one boundary. Fixed and filled axes resolve first,
then intrinsic width, then intrinsic height. On an unbounded axis fill
preserves the available range. During a natural size query, fill on the
queried axis leaves the content free to report its own demand.

## Arrange siblings

| Container | Container options | Per-child declaration |
| --- | --- | --- |
| `Row` | `gap`, `arrangement`, vertical `align` | `RowItem` / `cx::row_item` |
| `Column` | `gap`, `arrangement`, horizontal `align` | `ColumnItem` / `cx::column_item` |
| `Stack` | `align` with `x` and `y` | `StackItem` / `cx::stack_item` |

An ordinary child uses the defaults. Each explicit item describes a direct
parent-child relationship and must produce one layout root. It adds no
layout or input node. Put a repeating child's key on its item. Keep the
condition outside the item if it can remove that root.

For a dynamic C++ list, use the matching scope. A row accepts a plain
element or a `RowChild`. The same rule applies to a column and a stack.

```cpp
cx::row({.gap = 8}, [&](cx::RowScope &items) {
    items.add(icon);
    items.add(cx::row_item({.weight = 1}, title));
    if (selected)
        items.add(mark);
});
```

```tsx
<Column modifier={modifier().width(240)} gap={8} align="center">
    <Text>Centered</Text>
    <ColumnItem align="end"><Text>At the end</Text></ColumnItem>
</Column>
```

Alignment moves the child within its allocation. The choices are `start`,
`center` and `end`. Horizontal start follows the layout direction.
An item's alignment overrides the container default on the specified axis.
A Stack measures ordinary children independently. Use `StackItem matchParent`
or `cx::stack_item({.match_parent = true}, overlay)` for a child that should
take the resulting size without contributing to it.

A linear layout reserves gaps, then measures unweighted children in
logical order against the remaining maximum. An early child using fill
on the main axis can consume the entire remaining space. Use a weighted
item to leave room for unweighted siblings at both ends.

- A positive weight requests its exact share of the remainder.
- `weight={loose(1)}` or `.weight = cx::loose(1)` requests up to one share.
  Unused space stays with the parent.
- Omit the weight for natural sizing. A weight of zero is invalid.
- Without a finite main-axis maximum, children use their natural sizes.
  A maximum intrinsic query instead asks how much space would satisfy the
  proportions. Two equal weights with natural widths 40 and 100 need 200
  in that query and 140 in ordinary unbounded measurement.

After measurement, `arrangement` distributes any spare space. Choose
`start`, `center`, `end`, `spaceBetween`, `spaceAround` or `spaceEvenly`.
The base gap is reserved first.

## Menus and scrolling

The model picker in `examples/js/menu.tsx` sizes a panel to its widest
item. A vertical ScrollView lets the content grow vertically and takes
the measured size within its own bounds. Use `axis="horizontal"` to switch
axes. Apply padding to the content root if it should scroll with the items.

```tsx
<Popup placement={{ kind: "anchor", anchor, widthPolicy: "content" }}
       inset={12} onDismiss={close}>
    <Column role="menu" modifier={modifier()
        .width({ min: 160, max: 360, prefer: "max-content" }).padding(6)}>
        <ScrollView modifier={modifier().width("fill").height({ max: 240 })}>
            <Column modifier={modifier().width("fill")}>{items}</Column>
        </ScrollView>
    </Column>
</Popup>
```

An anchored popup can also use `"anchor"` for the anchor width or
`"atLeastAnchor"` for a lower bound. The host applies edge insets first.
Use a full-window PopupHost for window-relative placement.

An ordinary scroll view includes offscreen children in intrinsic queries.
Lazy layouts require a finite viewport on the scrolling axis. They cannot
infer the widest item from a visible subset. Give such a panel a known
width. WithConstraints selects content during normal measurement. Put the
intrinsic request inside the selected branch.

## Write a component

Forward the caller's modifier once to the intended layout root. Append
internal defaults with `then`. Keep each item declaration where its parent
can interpret it. A reusable title does not need to know about weights.

```tsx
function Card({ modifier: outer = modifier(), children }: {
    modifier?: Modifier, children: Element
}) {
    return <Column modifier={outer.then(modifier().padding(12))}>
        {children}
    </Column>
}
```

Use [`--root`](native-components.md#layout-and-input-ownership) for a
generated single-root native component. Implement custom positioning
in a native layout strategy. A strategy may use `query_child` for a
natural contribution or `probe_child` to try constraints. Measure each
participating child once with `measure_child` and place it using its
measured size. A mapped placement must preserve that local size.
Grid tracks, lazy item keys and masonry geometry belong to their controls.

## Migrate an existing layout

| Previous expression | What to write |
| --- | --- |
| Width, height or padding directly on a TSX element or C++ Element | Build a single modifier in outside-to-inside order. Keep the last value of an old repeated setter if it was intended to replace earlier values. |
| A title with `fillWidth` between two icons | Put the title inside a weighted RowItem so both icons get measured first. |
| Per-child alignment or stretch | Set the container default or override one item. Use fill for a bounded dimension, or matchParent for a Stack overlay. |
| Scroll view fit flags | Omit sizing on an axis that should shrink. Apply fill to the viewport on an axis that should expand. |
| `matchAnchorWidth` | Set `widthPolicy` to `"anchor"` on the anchor placement object. |
| Native binding with `--styled` | Declare a single layout root with `--root` and regenerate the binding and types together. |

Native controls can set a default size and padding in `NodeStyle`. These
defaults are inside the caller's modifier chain. A caller requesting width
100 and padding 8 passes width 84 to the native control. Its default width
60 yields to that tight constraint. With 4 more units of native padding on
each side, 76 units remain for the content.
