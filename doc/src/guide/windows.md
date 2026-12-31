# Desktop windows

Use `vui::host::WindowGroup` for independent top-level windows on Linux, Windows and macOS. Open and drive the group on one UI thread, which must be the main thread on macOS. For a single window, `Application::open` and `Application::run` remain available.

## Open two windows

`open` takes ownership of its hooks and optional wake callback. Set up each document through `get(id)` before calling `run`. Keep anything captured by reference alive until the window closes.

```cpp
import vui.host;
using namespace vui;
using namespace vui::host;
using namespace rstd::prelude;

auto run_windows() -> bool {
    WindowGroup windows;
    auto open = [&](const char *title) {
        auto hooks = callback_hooks(
            [](const HostEvents &) -> Result<empty, UiError> { return Ok(empty {}); },
            [](const AdvanceResult &) -> Result<empty, UiError> { return Ok(empty {}); },
            [](const FrameEvent &) -> Result<empty, UiError> { return Ok(empty {}); },
            [] { return true; });
        auto id = windows.open({ .title = title, .width = 480, .height = 320 },
                               rstd::move(hooks)).unwrap();
        auto &doc = windows.get(id)->session().document();
        doc.mount(doc.create<Stack>(NodeStyleBuilder {}.width(480).height(320).build()).unwrap()).unwrap();
        return id;
    };

    auto editor = open("Editor");
    auto preview = open("Preview");
    bool ok = true;
    auto result = windows.run([&](WindowId id, const WindowResult &result) {
        ok &= result.is_ok();
        if (id == editor)
            windows.request_close(preview);
    });
    return result.is_ok() && ok;
}
```

The example asks the preview to close when the editor closes. By default each window lives independently. Check the result of `open` in applications that need to recover from initialization errors.

## Lifetime

- **Open** starts after native window and renderer initialization. Use this time to mount UI, configure the renderer and attach observers.
- **Running** starts when the group starts the window's render worker. You can open more windows from hooks or the completion callback. They start on the next turn.
- **Closing** starts when `on_close_requested()` returns true. Returning false consumes that request and keeps the window alive. Native close, `request_close(id)` and `request_close_all()` all go through this hook. Each window decides independently.
- After the session closes and rendering drains, the group removes the entry and releases its resources before calling the completion callback. `get(id)` now returns null and `phase(id)` returns None. IDs are unique within a group.

Treat the pointer returned by `get` as a borrow. Store the ID for later lookups. Leave driving the application and closing its native window to the group. Use a session dispatcher or a waker to reach the UI thread from a worker.

A window failure goes to the completion callback as a failed `WindowResult`. Other windows continue. A shared wait failure stops the group and is returned by `run`. The loop exits when no windows remain after the callbacks, including any windows they opened.

## Waiting and rendering

Each entry owns a UI session, renderer and render worker. The group waits for the earliest deadline or a native, application, runtime or renderer signal. A wake for one window can return the shared wait without requesting a UI advance in its siblings. On Windows, two or more active UI runtimes have separate completion ports, so each wait is capped at 8 ms while they overlap.

For a manual loop, pass a nonempty slice of distinct open windows to `Window::wait_any`. Each `WindowWait` may also reference the window's UI session. The timeout is in milliseconds. Poll each window afterwards to drain its own events and drive its session.

[Window context menus](desktop.md#window-context-menus) belong to their parent window. They have no group ID and cannot keep the loop alive.
