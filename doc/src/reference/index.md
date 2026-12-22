# Reference

## Packages and modules

Use the module name in C++ `import` declarations.

| Package | Module | Purpose |
| --- | --- | --- |
| `vui` | `vui` | UI sessions, documents, layout, input, and semantics |
| `vui` | `vui.compose` | Components, state, effects, and composition |
| `vui` | `vui.jsx` | JSX runtime and layout module sources for [static hosts](../guide/static-jsx.md) |
| `vui` | `vui.js` | VecJS pages and native bindings with the `js` feature |
| `vui` | `vui.testing` | In-process UI tests |
| `vui-render` | `vui.render` | Rendering |
| `vui-host` | `vui.host` | Windows, the application loop, and frame events |
| `vui` | `vui.debug` | Optional native session endpoint and local transport |

## Window debugging

On native platforms, the optional `debug` feature exposes `vui::debug::attach`
through `vui.host`. The application chooses which window to expose and which
permissions to grant. See [Debug a window](../guide/debugging.md) for the
application lifecycle.

The `vui-tools` package provides [`vui-mcp`](vui-mcp.md), a command-line
bridge between an MCP client and the window.
