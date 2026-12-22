# Scrolling and popups

## Size a menu to its contents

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

Create the anchor with `remember([], createNodeRef)` and pass it to the
trigger's `nodeRef`. Render the popup while it is open and clear the open
state in `onDismiss`.

An anchored popup can also use `"anchor"` for the anchor width or
`"atLeastAnchor"` for a lower bound. The host applies edge insets first.
Use a full-window PopupHost for window-relative placement.

## Choose a viewport

An ordinary scroll view includes offscreen children in intrinsic queries.
Lazy layouts require a finite viewport on the scrolling axis. They cannot
infer the widest item from a visible subset. Give such a panel a known
width.

For layouts that change with the viewport, see
[Responsive layouts](responsive.md).
