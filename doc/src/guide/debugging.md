# Debug a window

An application can expose a single window on a loopback TCP port. Linux also
supports a private Unix socket. A separate process runs `vui-mcp` and exchanges
MCP messages with your client over standard input and output. The application
starts listening only when it explicitly attaches the service.

## Choose a TCP port

Choose an unused port from 1 to 65535. Generate a fresh 32-byte random key for
each session and pass its 64 hexadecimal digits as `VUI_DEBUG_TOKEN` to the
application and the bridge. For example, a Python launcher can create the
environment for both child processes with the following code.

```python
import os
import secrets

env = dict(os.environ, VUI_DEBUG_TOKEN=secrets.token_hex(32))
```

Keep this value out of command lines, logs, and unrelated child processes.
Both peers verify the key during the handshake. The connection carries
unencrypted messages over `127.0.0.1`. Keep the port local.

## Attach to Vui Host

Import `vui.host`. In a desktop application, attach on the UI thread after
`app.open` succeeds and before `app.run`. This example gives clients read-only
access to the semantic tree through `vui-mcp --port 7810`.

```cpp
auto lease = vui::debug::attach(app, {
    .port = 7810,
    .write = false,
});
if (!lease) {
    rstd::io::eprintln("{}", lease.unwrap_err().as_str());
    return 1;
}
auto result = app.run(hooks);
```

Keep the returned lease alive for the duration of the run. Releasing it stops
the service. An application accepts one observation lease at a time. On Android,
call `vui::debug::attach(*this, options)` during `AndroidApplication::configure`
and keep the lease in the application. UI samples become available once the
first surface is ready. Applications without a launch environment can supply
the same hexadecimal key directly in `Options::token`. The service reads that
value during attachment. The bridge still takes its key from `VUI_DEBUG_TOKEN`.

## Use a Unix socket on Linux

For a Unix socket, set `.socket = socket_path` and leave `.port` unset.
Connect with `vui-mcp --connect PATH`. This mode uses a local credential file.

Use a fresh absolute path for `socket_path` in a private directory owned by the
current user, such as one created by `mktemp -d` with mode `0700`. The endpoint
creates credentials next to the socket and removes them on normal shutdown.
After a crash, start with a new private directory.

The service checks the local user. The bridge reads the credential from
`PATH.key`, where `PATH` is the socket path. Any process under the same account
with access to the file can use the granted permissions for the lifetime of the
endpoint. Keep the file private and out of version control.

## Choose what to expose

By default, clients can read public semantics and wait for changes. Set
`write` to true to allow actions advertised by the target controls.

The service excludes password subtrees before merging semantics. Other labels
and values may be sensitive. Only expose windows suitable for these clients.

## Inspect a measurement

Set `.inspect = true` when attaching the service. For TCP, supply a second,
distinct key in `VUI_DEBUG_INSPECT_TOKEN` and use `vui-mcp --inspect-port 7810`.
For a Unix socket, use `vui-mcp --inspect PATH`. The inspection client can
call `debug_inspect` to read layout and semantics together. It cannot dispatch
actions. Inspection omits sensitive subtrees and withholds measurements from
their ancestors.

The optional `measurement` on a layout entry describes the last successful
measurement. Read `modifiers` from the outside in, then `frame` for the native
node. Each boundary has `input` and `content` constraints in the order
`[minWidth, maxWidth, minHeight, maxHeight]`. A null maximum means unbounded.
`output` gives the width and height returned to the caller. If a request was
clamped, `widthLimit` or `heightLimit` identifies the affected minimum, maximum,
preferred length, intrinsic demand or padding.

For example, a menu can query a natural width of 420 and receive a maximum
width of 360. In that case the query reports 420, the sizing modifier reports
`widthLimit: "intrinsic"`, and its output width is 360.

- `reason` distinguishes initial measurement, a change in constraints,
  invalidation and a change in inherited padding. A cache hit keeps the
  previous measurement.
- `queries` records the requested axis, input and result. A probe returns both
  dimensions. Modifier and direct child indices start at zero.
- `allocations` shows each weighted child's share of the available space and
  whether the child must fill it.

Each list retains up to 32 entries per node. Check `measurement.truncated` for
omitted details. Use the reply's `window` and `cursor` to continue a page.

For local C++ inspection and failed intrinsic queries, see
[Layout inspection](layout-inspection.md).

## Use a custom event loop

If you drive a `UiSession` yourself, import `vui.debug` and keep a
`vui::debug::Endpoint` on the UI thread.

1. Call `listen(session, options)` and check its result.
2. After each successful UI advance and application checks, call
   `after_advance(surface)`. When it returns true, schedule another normal
   advance so the endpoint can observe the result of an action.
3. Call `close(failed)` before destroying the session. Pass true if the run failed.

See [`vui-mcp`](../reference/vui-mcp.md) for connection options and tool arguments.
