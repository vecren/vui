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

## Native drawing

`vui::Canvas` records drawing commands and UI insertion points. The session
resolves child nodes, clips and dynamic content when it builds a frame. For
reusable artwork, record a `vecdraw::DisplayList` with
`vecdraw::DisplayListRecorder` and call `canvas.draw_list(list, transform)`
inside a Vui paint callback. The list owns its drawing resources. It can also
be rendered offscreen without a UI session.

`vui::DisplayListRecorder` keeps UI bindings alongside the drawing commands.
Use `vui::canvas::plan` to build a `vui::FramePlan` from its result. The plan
extends `vecdraw::Frame` with UI image and content queries.
Use `vui::gpu::Renderer` for window presentation and
`vui::canvas::rasterize` for native bitmap output. A failed rasterization
returns `vui::canvas::RenderError`. Format the error directly for a diagnostic
or inspect its variant, for example `is_Scene()` and `as_Scene().cause` for
the pass and draw indices.

## Window debugging

On native platforms, the optional `debug` feature exposes `vui::debug::attach`
through `vui.host`. The application chooses which window to expose and which
permissions to grant. See [Debug a window](../guide/debugging.md) for the
application lifecycle.

The `vui-tools` package provides [`vui-mcp`](vui-mcp.md), a command-line
bridge between an MCP client and the window.
