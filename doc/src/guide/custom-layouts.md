# Custom layouts

Use a native strategy when a control owns its children's geometry.
Lazy item keys and masonry placement belong to the control.
For a row, column, wrapping layout, grid or stack, use the [built-in containers](containers.md).

## Measure and place

A strategy receives a `LayoutMeasureContext` in `measure` and a
`LayoutArrangeContext` in `arrange`. Import `vui` for these interfaces.

| Operation | Result | When to use it |
| --- | --- | --- |
| `query_child(i, axis, limits)` | A length | Ask for a natural contribution along one axis. |
| `probe_child(i, limits)` | A size | Try a set of constraints before deciding the final bounds. |
| `measure_child(i, limits)` | A size | Measure each participating child once with its final constraints. |
| `desired_child(i)` | The measured size | Read a child's size during placement. |
| `arrange_child(i, slot)` | Placement result | Assign a rectangle in the parent's content coordinates. |
| `place_child(i, placement)` | Placement result | Map a child into a slot while preserving its measured local size. |

For example, a panel with horizontal insets can query the child's natural
width, add both insets and clamp the sum to the parent's bounds. Subtract
the insets from that result before measuring the child. During placement,
offset the child by the leading inset. Propagate a failed query or measurement
before using its result. See `cx::intrinsic_inset` in
`core/src/compose/intrinsic_layout.cppm` for the complete implementation.

A slot can be larger than the measured child. For example, a horizontal
split inside a vertical scroll view can give both panes an 80-high slot
while the shorter pane stays 40 high. Use a tight constraint during
measurement if both children must fill the height. An AnchorLayout with
a stretched, unbounded axis probes for the natural reference extent before
assigning fractions. A FlowRow clips overflowing rows at its bounds.

## Query lifetime

A query may run repeatedly and must leave the tree, placement and
application state unchanged. Each width, height and probe result records
its state reads. A measurement subscribes to the queries it actually
uses, including cache hits. A successful replacement retires the old
reads. A failed update leaves the previous subscriptions active.

Use `measuring_intrinsics()` to detect a query. A probe can have no
`intrinsic_axis()`. If the control cannot answer, return
`UiError::UnsupportedIntrinsic`. See [Layout inspection](layout-inspection.md)
to identify the requesting boundary.

## Parent data

The context lends child data for the duration of the callback.
Keep custom parent data on the direct relationship. A new parent or an
explicit `install_layout` replacement invalidates the old relationship.
In a batch, updating the same strategy type retains child data. A change
of strategy type drops it unless the batch declares the data again.
Use the item APIs for built-in weights and alignment. Reserve custom
`ParentDataKey` values for your own strategy.

For an editor that owns its own children, [Static JSX hosts](static-jsx.md)
shows how to reuse `ContainerLayout` for both measurement and placement.
