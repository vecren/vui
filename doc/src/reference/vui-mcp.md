# vui-mcp

`vui-mcp` connects one MCP stdio client to a [running window](../guide/debugging.md).
Choose one endpoint. Closing the bridge ends that connection and leaves the
application running.

| Command | Endpoint | Credentials |
| --- | --- | --- |
| `vui-mcp --port PORT` | TCP on `127.0.0.1`, port 1–65535 | `VUI_DEBUG_TOKEN` shared with the application |
| `vui-mcp --connect PATH` | Absolute Unix socket path on Linux | `PATH.key` |
| `vui-mcp --inspect-port PORT` | TCP inspection on `127.0.0.1` | `VUI_DEBUG_INSPECT_TOKEN` |
| `vui-mcp --inspect PATH` | Unix socket inspection on Linux | `PATH.inspect-key` |

Automation connections expose `ui_snapshot` and `ui_wait` by default. When the
window grants `write` access, `tools/list` also includes `ui_act`. An inspection
connection exposes only `debug_inspect` and requires the window to enable `inspect`.

The bridge exchanges one JSON-RPC message per line. It accepts per-request
metadata for protocol version `2026-07-28` and the initialization handshake for
`2025-11-25`. Read the tool result from `structuredContent`. Check `isError`
before using the returned data. The examples below show the `arguments` object
of a `tools/call` request.

## debug_inspect

Call with `{}` or an optional `limit` from 1 to 512. The reply contains semantic
`nodes`, visual `layout` entries and the last completed `frame` identity when
available. Match entries by `object` within the sample. These identifiers
cannot be used as action references.

Each layout entry includes `layoutRect`, an optional `layoutSlot`, and an
optional [measurement](../guide/debugging.md#inspect-a-measurement). A page
can end early when measurements contain many queries or modifiers. If
`truncated` is true, pass only `window` and `cursor` to continue that sample.

## ui_snapshot

Start with `{}` to read the public semantic tree. Save the returned `window`
for subsequent calls on the connection. To narrow the result, supply a `match`.
For example, locate the **Create** button inside a **New folder** dialog by
role, exact label, and ancestor.

```json
{
  "match": {
    "role": "button",
    "label": "Create",
    "within": { "role": "dialog", "label": "New folder" }
  }
}
```

`within` accepts a unique ancestor selector or an object containing only its
`ref`. For collection items, `match.position` takes zero-based `row` and `column`.
The result includes `nodes`, the total number `matched`, and a `sample` identifier.

Pages default to 128 entries. Set `limit` from 1 to 512. While `truncated` is true,
pass only `window` and the latest `cursor` to the same tool. Each cursor works once.
All pages in a sequence refer to the original sample.

## ui_wait

Pass `window` and `expect.all` with 1 to 32 conditions. All conditions must hold
in the same observation. An optional `after` sample requires a newer observation.
Waiting does not scroll or move focus.

Each condition contains a `match` and an optional `count`.

- The default `count` of 1 requires a unique match. Multiple candidates return
  `ambiguous`. Use `state` to require properties such as `enabled` or `checked`.
- A `count` of 0 requires absence in the authorized semantic tree within the
  specified scope. Omit `state`. A panel can still be animating out.

## ui_act

Send a current `ref` from this connection and an action listed by the node.
If the window has lost focus, the service returns `window_unfocused` with
`dispatch` set to `not_started`. Bring the window to the foreground and
check the target again before acting.

Replace the two placeholders with values from the snapshot. This request
activates **Create** and waits for the dialog to leave the semantic tree.

```json
{
  "window": "<window>",
  "ref": "<create-button-ref>",
  "action": "activate",
  "expect": {
    "all": [
      { "match": { "role": "dialog", "label": "New folder" }, "count": 0 }
    ]
  }
}
```

Only `scrollToPosition` takes a `position` argument, with both `row` and `column`.
The service consumes the reference when dispatch begins. After a handled action
it waits for a successful UI advance beyond the dispatch `barrier`, even if
`expect` was omitted. To confirm that the application created the folder, add
a condition that matches the new entry in the file list.

## Timeouts and recovery

Both `ui_act` and `ui_wait` accept `timeoutMs` from 1 to 60000, defaulting to 5000.
On timeout or failure, check `dispatch` before deciding what to do next.

| Value | Meaning |
| --- | --- |
| `not_started` | The action did not enter dispatch. |
| `rejected` | The target declined the action. |
| `handled` | The application handled the action. An expected outcome may still be pending. |
| `unknown` | The outcome is uncertain. Read the current state before considering another action. |

Cancellation cannot roll back application work. Never retry an uncertain write
automatically. A window retains up to 24 snapshots. References and cursors expire
after at most 30 seconds and can be evicted earlier. On `stale_ref`,
`target_changed`, or `stale_cursor`, take a new snapshot and select the target
again. Applications remain responsible for distinguishing business objects that
reuse the same mounted control and identical semantics.
