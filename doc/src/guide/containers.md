# Row, Column and Stack

Use a Row for a horizontal sequence, a Column for a vertical sequence
and a Stack for overlapping children. In C++, `cx` denotes `vui::compose`.

| Container | Container options | Per-child declaration |
| --- | --- | --- |
| `Row` | `gap`, `arrangement`, vertical `align` | `RowItem` / `cx::row_item` |
| `Column` | `gap`, `arrangement`, horizontal `align` | `ColumnItem` / `cx::column_item` |
| `Stack` | `align` with `x` and `y` | `StackItem` / `cx::stack_item` |

An ordinary child uses the defaults. Each explicit item describes a direct
parent-child relationship and must produce one layout root. It adds no
layout or input node. Put a repeating child's key on its item. Keep the
condition outside the item if it can remove that root.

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

A linear layout reserves gaps, then measures unweighted children in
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
