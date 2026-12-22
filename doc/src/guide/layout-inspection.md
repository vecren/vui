# Layout inspection

To diagnose a clipped title, start with the Row and trace its width down
to the text. Acquire the inspection handle on the UI thread before the
update you want to observe.

```cpp
auto inspection = document.inspect_layout();
auto update = document.update({ 800, 600 });
auto sample = inspection.get(row);
```

Acquiring a handle does not force a measurement. A cache hit keeps the
last successful sample, so a node can have no sample yet. Handles share
the captured data. Releasing the last handle stops collection.

## Follow the width

1. Check the Row's incoming maximum. Follow the modifier boundaries
   from outside in and check the native frame for additional padding.
2. Check the weight allocations after gaps and unweighted children.
   In the [title example](layout.md#reserve-space-for-a-title) the title
   should receive 236 of the Row's 300 units.
3. Inspect the child's own constraints. A loose allocation allows the
   child to use less than its share. A maximum intrinsic query records
   the natural demand before the parent clamps it.

Each list holds up to 32 entries. See [Inspect a measurement](debugging.md#inspect-a-measurement)
for the remote fields, truncation flag and inspection permissions.

## Locate a failed query

If an update fails, the inspector keeps the last committed sample. Use
`document.layout_failures()` for the failure itself. For
`LayoutIssue::UnsupportedIntrinsic`, check `node` and `axis`, then follow `requester`,
`child`, `modifier` and `role` when present. A two-dimensional probe has
no single axis. Check whether a [lazy viewport](scrolling.md) or
[constraint-dependent branch](responsive.md) needs an explicit bound.
