# Modifiers and sizing

The C++ examples use `namespace cx = vui::compose;` after `import vui.compose;`.
In TSX, import `modifier` and the `Modifier` type from `"vui"`.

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

Use the same preferences for height. Use any combination of `min`, `max` and
`prefer` to constrain a preference. Omitted preferences use automatic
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

In C++, `element.modifier(a).modifier(b)` has the same order as
`element.modifier(a.then(b))`. To wrap a root that already has its own
defaults, return `cx::with_outer_modifier(root, caller)`. Put the modifier
on a concrete root inside a Fragment or Provider. A transparent group
does not choose a child to receive it.

Use [`--root`](native-components.md#layout-and-input-ownership) for a
generated single-root native component.

## Native defaults and animations

Native controls can set a default size and padding in `NodeStyle`. These
defaults are inside the caller's modifier chain. A caller requesting width
100 and padding 8 passes width 84 to the native control. Its default width
60 yields to that tight constraint. With 4 more units of native padding on
each side, 76 units remain for the content.

Native width and height animations and presentation leases use the
native frame, including its padding. Both animations can start from the
same layout before the next sample. For a natural frame of 60 with
8 units of outer padding on each side, the initial animation value is 60
and the displayed width is 76. Restoring an automatic preference lets the
content determine its size again.
