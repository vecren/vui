# Native components in TSX

A component library can publish a VecJS module alongside its Compose API. The
application enables the library's JS feature, includes its declarations in the
TypeScript project, and passes the module to `vui::js::Page::load_with` or
`load_package`. Register the same module names when building a bytecode package.
Keep the module descriptors alive through page initialization.

## Choose the boundary

Use a single aggregate for the exported component's properties. A typical
checkbox takes a label, a checked value and an optional change handler.

```cpp
struct CheckboxProps {
    String label;
    bool checked {};
    vui::compose::OptionalAction<void(bool)> on_change;
};

[[vui::compose]]
auto checkbox(const CheckboxProps &props) -> vui::compose::Element;
```

The application owns the checked value. The component calls its handler with
the next value. Use `Action<void(...)>` for notifications and
`Action<ComposeResult<empty>(...)>` to propagate failures to a native caller.
An exception from a JS notification reaches the composition's action error
channel. Both kinds of handler stop calling JS once the page or composition
closes.

Use `Content` for children and `ContentFor<Scalar>` for a slot receiving a
number, such as an icon size. A slot accepts static content or a function.
Evaluate the slot at its position in the Compose tree. Keep native drawing
objects and services inside the component and pass the values the slot needs.
Callback parameters use the native value codecs. Property input converters
apply only to the incoming properties.

## Generate the module and declarations

Enable `js` on `vui` and on the `vui-tools` tool dependency. The component
producer uses `vui-compose-plugin`. A downstream target reads the producer's
component metadata. For example, a package with a primary module
`app.bindings` that re-exports `:generated` can use this build script.

```lua
local target = lito.target({ kind = "lib", name = "app-bindings" })
local units = lito.plugin_outputs(target, "app-controls", "vui-compose-plugin", "components")
local output = lito.run({
  tool = lito.host_tool(target, "vui-tools", "vui-js-bindgen"),
  cwd = ".",
  inputs = { units },
  outputs = { "bindings.cppm", "controls.d.ts" },
  args = {
    "@INPUT:1@", "@OUTPUT:1@", "@OUTPUT:2@",
    "app.bindings:generated", "app::bindings", "app/controls",
    "--component", "app::checkbox", "Checkbox", "label,checked,on_change=onChange",
    "--root", "Checkbox",
  },
})
lito.target_add_generated_source(target, output.outputs[1])
lito.target_add_metadata(target, output.outputs[2])
```

The C++ entry point is `app::bindings::vecjs_module()`. Include
`core/types/index.d.ts` from Vui and the generated `controls.d.ts` when
checking TSX. Use matching versions of the plugin and generator. Regenerate
both outputs after changing the selected properties or the metadata format.

```tsx
import { state } from "vui"
import { Checkbox } from "app/controls"

export function Settings() {
    const visible = state(true)
    return <Checkbox label="Show details" checked={visible.value}
        onChange={value => { visible.value = value }} />
}
```

## Layout and input ownership

See [Modifiers and sizing](modifiers.md) for the sizing rules and the
order in which the root applies its modifier chain.

Opt in to `--root` when the component has one root to receive `RootProps`.
It binds the same modifier, node reference, cursor, drag, context
menu and input behavior as built-in components. Leave providers and fragments
unstyled. A handwritten native view can use `NativeProps::bind_root` directly.

Each generated component accepts its own selected fields plus the groups
enabled for that export. A domain field can be named `width` even on a
styled component. Undeclared fields, including ones supplied by a JSX
spread, fail during composition. `key` belongs to JSX and never reaches
the component. The generator rejects collisions with enabled groups.

Import `vui.js.inputs` in component declarations that need the text input
types. This keeps the JS runtime out of the component interface. The full
`vui.js` module re-exports these types.

A composite editor can include a selected `vui::js::TextFieldProps` field.
The generator expands it into the shared `TextFieldInputProps` at the top
level. Pass the model and focus requester to the actual editor, apply the
input options with `BasicTextFieldOptions::with_input`, and attach
`editor_modifier` there. Key and focus handlers are available even without
`--root`. With `--root`, the outer component receives
`bind_outer` so that key and focus handlers run only at the editor.
`createTextFieldState` retains text, selection, composition and undo history.
Its `maxLength` counts UTF-16 code units. A visual character counter may use
a different unit and does not constrain edits.

Use `NativeProps::optional<T>` or `required<T>` for typed handles including
`NodeRef`, `ScrollState`, `LazyState` and `vui::js::TextFieldBinding`. Retain
the decoded values, never the borrowed `NativeProps`. One
`vui::compose::ScrollState` can control one single-axis viewport at a time.
Use `scroll_availability_value()` for end buttons and `position_value()` for
offsets. Keep item-based navigation on `LazyState`.

## Desktop file selection

Enable `js` on `vui-host` and import `vui.host.js` alongside `vui.js`.
The host chooses which pages can import `vui/file-chooser` and which window
owns their dialogs. Include `host/types/file-chooser.d.ts` in the page's
TypeScript project. Keep `vui/file-chooser` external when packaging the page.

```cpp
auto page = vui::js::Page::load_with(path, { vui::host::file_chooser_module() }).unwrap();
auto chooser = vui::host::local_file_chooser.provides(window.desktop());
composition.set_content(vui::compose::provide({ chooser }, page.content())).unwrap();
```

```tsx
import { Button } from "vui"
import { FileChooser } from "vui/file-chooser"

<FileChooser key={documentId} multiple onResult={(uris, error) => {
    if (error === null) attachFiles(uris)
}}>
    {launch => <Button onClick={launch}>Attach files</Button>}
</FileChooser>
```

Call `launch` from an event. It returns `false` while a request is pending
or after unmount. A request can complete synchronously. Missing window
context reports `"unavailable"`, and user cancellation reports `"cancelled"`.
Results contain URIs. Changing the JSX key or unmounting detaches the
receiver and asks the host to cancel. Close the composition before closing
the page to run its cleanup handlers.

Run `vui-js-run --file-chooser examples/js/files.tsx` to try the example.
The runner leaves the module unavailable by default.

## Maintaining the built-in properties

The public declarations in `core/types/index.d.ts` and its references define
the property names for built-ins, layout records and the shared input groups.
When changing them, make TypeScript 5.9.3 available to Node and run
`node tools/generate-js-props.cjs` at the repository root. Commit both
generated headers alongside the declarations. Use `--check` to verify
that the headers match. Building or consuming the packages does not
require Node. New properties still need a native decoder and a test.
