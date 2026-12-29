# Rows, columns, wrapping, grids and stacks

Use a Row for a horizontal sequence, a Column for a vertical sequence
and a Stack for overlapping children. In C++, `cx` denotes `vui::compose`.

| Container | Container options | Per-child declaration |
| --- | --- | --- |
| `Row` | `gap`, `arrangement`, vertical `align` | `RowItem` / `cx::row_item` |
| `FlowRow` | `gap`, `rowGap`, `maxItemsPerRow`, `arrangement`, vertical `align` | `RowItem` / `cx::row_item` |
| `FlowColumn` | `gap`, `columnGap`, `maxItemsPerColumn`, `arrangement`, horizontal `align` | `ColumnItem` / `cx::column_item` |
| `Grid` | `minColumnWidth`, `gap`, `rowGap`, vertical `align` | `RowItem` with `align` only |
| `Column` | `gap`, `arrangement`, horizontal `align` | `ColumnItem` / `cx::column_item` |
| `Stack` | `align` with `x` and `y` | `StackItem` / `cx::stack_item` |

An ordinary child uses the defaults. Each explicit item describes a direct
parent-child relationship and must produce one layout root. It adds no
layout or input node. Put a repeating child's key on its item. Keep the
condition outside the item if it can remove that root.

## Wrap a row

```tsx
<FlowRow gap={8} rowGap={6} align="center" maxItemsPerRow={4}>
    {tags.map(tag => <Chip key={tag.id} label={tag.label} />)}
</FlowRow>
```

Each child gets the whole available row width for measurement. A child
that fits exactly stays on the line. The next line starts below the
tallest child plus `rowGap`, which defaults to `gap` in TSX. With no
width limit only `maxItemsPerRow` can force a break. Omit the count
to let width alone decide. Each line uses its own `arrangement`.
Children keep their keys and parent across line breaks. A mounted
FlowRow clips rows overflowing its height.

The width measured before weight allocation determines whether an item
fits. Prefer a natural or explicit width for a weighted child. A child
requesting the full width starts its own row. After choosing the members,
each row divides the remaining space among its own weighted children.
With `loose(1)` a child may leave room unused. The next row keeps its
members even if they would fit in the leftover space.

In C++, `cx::flow_row(children, options)` takes `column_spacing`,
`row_spacing` (default zero), `max_items_per_row` (zero for unlimited),
`align` and `arrangement`. An explicit `arrangement` overrides the
older `row_alignment`. `reverse_items_in_row` affects order within
each line. `right_to_left` requests placement from the right.

## Wrap a column

```tsx
<FlowColumn gap={6} columnGap={18} maxItemsPerColumn={3}>
    {notes.map(note => <Note key={note.id} value={note} />)}
</FlowColumn>
```

Each column takes the width of its widest item. Give the container a
bounded height to wrap naturally. The count can also force a new column.
`columnGap` defaults to `gap` in TSX. `ColumnItem` weights apply within
one column. In C++ use `cx::flow_column(children, options)` with
`row_spacing`, `column_spacing`, `max_items_per_column`, `align` and
`arrangement`.

## Align a grid across rows

```tsx
<Grid minColumnWidth={100} gap={10} rowGap={8} align="center">
    {covers.map(cover => <Cover key={cover.id} data={cover} />)}
</Grid>
```

Grid fills the bounded width. At 320 units this example gives three
columns of 100. At 319 it gives two columns of 155 and 154. A partial
row uses the same tracks. A single column may shrink below its minimum
if the available width is smaller. Without a width bound, each item gets
the minimum width in one row. Height follows the tallest item per row.
`RowItem` may override vertical alignment. Weights and horizontal
arrangement are unavailable because the grid assigns column widths.
For C++ use `cx::grid(children, { .min_column_width = 100, .column_spacing = 10, .row_spacing = 8 })`.
For virtual scrolling use the lazy grid controls.

## Item identity

Use separate keys for the item and its content when they have different
lifetimes. In the following list, sorting preserves each row. Changing a
revision recreates the editor inside that row. Changing only the weight or
alignment preserves the editor.

```tsx
<Column>
    {documents.map(doc => (
        <ColumnItem key={doc.id} align="start">
            <Editor key={doc.revision} document={doc} />
        </ColumnItem>
    ))}
</Column>
```

In C++, use `cx::column_item(options, content.key(revision)).key(id)`.
Keep item keys unique among siblings. A compiled call site supplies
positional identity when a key is absent. Without an outer key or
call site, a C++ item keeps its content's sibling identity. This allows
adding or removing the item options around an existing keyed child.

C++ evaluates the content argument before entering `column_item`. If a
synchronous `[[vui::compose]]` call in a loop remembers state, use
`auto group = cx::group(id)` before evaluating the call.

## Building a child list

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

## Alignment and overlays

Alignment moves the child within its allocation. The choices are `start`,
`center` and `end`. Horizontal start follows the layout direction.
An item's alignment overrides the container default on the specified axis.
A Stack measures ordinary children independently. Use `StackItem matchParent`
or `cx::stack_item({.match_parent = true}, overlay)` for a child that should
take the resulting size without contributing to it.

Choose either `matchParent` or an alignment override on a StackItem.
Combining them is invalid in both TSX and C++.

## Weights and spacing

A Row or Column reserves gaps, then measures unweighted children in
logical order against the remaining maximum. An early child using fill
on the main axis can consume the entire remaining space. Use a weighted
item to leave room for unweighted siblings at both ends.

- A positive weight requests its exact share of the remainder.
- `weight={loose(1)}` or `.weight = cx::loose(1)` requests up to one share.
  The container does not redistribute unused space to other weighted children.
- Omit the weight for natural sizing. A weight of zero is invalid.
- Without a finite main-axis maximum, children use their natural sizes.
  A maximum intrinsic query instead asks how much space would satisfy the
  proportions. Two equal weights with natural widths 40 and 100 need 200
  in that query and 140 in ordinary unbounded measurement.

After measurement, `arrangement` distributes any spare space. Choose
`start`, `center`, `end`, `spaceBetween`, `spaceAround` or `spaceEvenly`.
The base gap is reserved first.

For example, give a Row a maximum width of 300, no gap and two equally
weighted children. If the first uses `loose(1)` and takes 60, the second
with weight 1 still gets 150. With a minimum width of zero the Row measures
210. With `modifier().width("fill")` the Row measures 300 and `arrangement`
positions the children within the extra 90 units.
