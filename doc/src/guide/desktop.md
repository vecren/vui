# Desktop services

Import `vui.host` and obtain `app.window().desktop()` after `Application::open`. Use the handle on the UI thread. It belongs to that opening of the window. A vetoed close keeps the handle valid. Closing and reopening the same window requires a new handle.

## Requests

Start requests in event handlers or local UI tasks. Keep the window event loop running while waiting. The host dispatches results when it drains the native event queue. A local coroutine can await the result directly.

```cpp
import vui.host;
using namespace vui;
using namespace vui::host;
using namespace rstd::prelude;
using namespace rstd::literals;

auto choose_notes(Desktop desktop) -> coro<void> {
    auto files = co_await desktop.choose_files({ .title = "Open notes"_Str, .multiple = true });
    if (!files)
        co_return;
    for (const auto &uri : *files)
        rstd::io::println("{}", uri);
}
```

Use one consumer per `DesktopRequest<T>`. Each receives a `DesktopOutcome<T>`, a result with a `DesktopError` on failure.

- `co_await` in a task scheduled by `UiSession::spawn_local` suspends the task and wakes it on completion.
- `take_result()` returns an optional result once. `pending()` indicates whether the request is still waiting.
- `rstd::move(request).then(callback)` returns a move-only `DesktopLease`. Keep it with the receiver. A ready result calls the callback immediately during attachment. Otherwise the callback runs on the UI thread. Closing or dropping the lease disconnects the callback and requests cancellation.
- `cancel()` resolves a pending request with `Cancelled`. Dropping a request also asks the system to stop. Printing and opening an external application can have irreversible effects. For `DesktopRequest<empty>`, `detach()` returns the submission status and lets the operation finish without a receiver.
- On window close, pending waiters receive `Unavailable` and callbacks are disconnected. Explicitly release callbacks before destroying the data they reference.

| Method | Success value |
| --- | --- |
| `choose_files(options)` | A vector of file URIs |
| `menu(position, menu)` | Selected item ID. Dismissal returns `Cancelled` |
| `open_uri`, `open_file`, `open_folder`, `reveal_item` | `empty` |
| `account(reason)` | `DesktopAccount` with ID, name and image URI |
| `screenshot(interactive)` | Image URI |
| `print_pdf`, `print_file`, `request_access` | `empty` |
| `inhibit(flags, reason)`, `location(options)` | A live session |
| Linux `screen_cast(options)` | A session, stream descriptors and a PipeWire remote |
| Linux `install_launcher`, `uninstall_launcher` | `empty` |

## Compose

Import `vui.host.desktop_compose` and `vui.compose`. In a composable, remember the launcher under the document's key and capture it in the click handler.

```cpp
auto picker = remember_file_chooser(desktop, compose::Key { document_id }, on_result);
auto open = [picker] {
    return picker.launch({ .title = "Open notes"_Str });
};
```

The source must be a copyable, equality-comparable implementation of `FileChooser`. Use a `Desktop` or inject an application-specific source implementing `choose_files(FileChooserOptions) const`. A test source can obtain a request from `DesktopPromise<Vec<String>>` and call `finish` when its answer is ready.

The launcher becomes active after commit. Each completion uses the latest committed `on_result(FileChooserResult)`. Launching twice while pending returns `Busy`. A stale launcher returns `Unavailable`. Changing the key, replacing the source or leaving the composition detaches the receiver. Call `picker.cancel()` to stop waiting explicitly. The [TSX file chooser](native-components.md#desktop-file-selection) requires explicit host installation.

## Sessions and subscriptions

Awaiting `inhibit`, `location` or `screen_cast` returns when the session starts. Keep the session to keep the resource active. Use `active()` for its current status and `finished()` for the terminal result. Calling `close()` or dropping the session stops it. A pending `finished()` reports `Cancelled` on local cancellation.

`LocationSession::next()` returns one optional fix per read. Unread updates coalesce to the most recent fix. A successful empty option means the provider ended the stream. Each session allows one pending completion waiter and one pending location read. A second waiter of the same kind receives `Busy`.

Keep the leases returned by `watch_appearance(callback)` and `file_drops(callback)`. Appearance listeners receive the cached value when available. Drops deliver a logical position and borrowed file URIs to each active listener. The last drop lease disables file drops. Use one owner for enabling drops on a window. Clipboard reads and writes continue through the input router, which checks focus, activation and the lifetime of the input target.

## Application registrations

Use `app.desktop_runtime()` or `group.desktop_runtime()`. All applications in a `WindowGroup` share the same runtime. A manual loop can create a `DesktopRuntime` and call `attach(window)` on each open window it drives.

```cpp
auto shell = app.desktop_runtime();
auto events = shell.observe(on_desktop_event);
auto search = shell.shortcut(3, {
    "Search notes"_Str, Key::K, { .shift = true, .control = true }
});
auto tray = shell.tray({ "Notes"_Str, "notes"_Str, commands() });
```

Keep the successful registration leases and the observation lease with their owner. Closing the registration lease unregisters that resource. A runtime supports one tray item and distinct shortcut IDs. Use `notify(id, notification)` to submit a notification and `remove_notification(id)` to withdraw it. Dropping an observer leaves submitted notifications alone. Check `desktop.capabilities().completes_with_event(service)` to distinguish immediate results from later `Service` acknowledgements. A registration can also fail later through revocation or loss of its desktop service.

When the first window closes, Linux redirects the service worker's wake signal to another window. Windows and macOS re-register the tray and shortcuts on a surviving window. Handle any registration failure through `observe`. macOS keeps a notification identity and pending replies per runtime. Windows balloons remain tied to their native notification icon. Closing the last window releases registrations and observers. Tray items do not keep the process running.

## Low-level window events

Direct `Window` calls use window-scoped resources. Use a single owner for a given native tray or shortcut. Read `HostEvents::desktop` in the wake callback of `Application::run` or `WindowEvents::desktop` from `Window::wait`. The host consumes replies for its own requests. Manually submitted requests still arrive with their original IDs. Appearance changes and file drops remain visible to the event loop.

| Window call | DesktopEvent | Meaning |
| --- | --- | --- |
| `set_system_tray`, `remove_system_tray` | `TrayAction(action)` | Primary activation uses 0. Menu selection uses the item ID. |
| `show_native_menu` | `MenuAction(request, action)` | Dismissal uses 0. Position is in window logical pixels. |
| `register_global_shortcut`, `unregister_global_shortcut` | `Shortcut(id)` | The desktop activated the binding. |
| `show_notification` | `Service(Notification, id, result)` on Linux and macOS | The system accepted or rejected the request. Display depends on system settings. |
| `remove_notification` | `Service(NotificationRemoval, id, result)` on Linux | The backend processed a withdrawal. System history may retain the notification. |
| `request_desktop` | `Update(request, update)` | A typed payload, session state or final result. |
| `request_file_chooser` | `Files(request, result)` | Open, save or directory selection. Success carries file URIs. |
| `set_file_drop(true)` | `FileDrop(position, uris)` | Files dropped into the window at a logical position. Disabled by default. |

Use distinct nonzero request IDs for outstanding menus, file dialogs, URI requests and desktop actions. `cancel_desktop_request(id)` attempts to cancel a pending native request. Linux also reports `Service(Tray, 0, result)` and `Service(Shortcut, id, result)`. Handle later errors such as a lost desktop service or revoked shortcut. Windows and macOS normally report registration errors directly.

### Direct window calls

```cpp
import vui.host;
using namespace vui;
using namespace vui::host;
using namespace rstd::prelude;
using namespace rstd::literals;

auto commands() -> NativeMenu {
    NativeMenu menu;
    menu.items.push({ 1, "Open…"_Str });
    menu.items.push({});
    menu.items.push({ 2, "Always on top"_Str, true, true });
    return menu;
}

auto install_tray(Window &window) -> DesktopResult {
    return window.set_system_tray({ "Notes"_Str, "notes"_Str, commands() });
}

auto register_search(Window &window) -> DesktopResult {
    return window.register_global_shortcut(3, {
        "Search notes"_Str, Key::K, { .shift = true, .control = true }
    });
}

auto choose_notes(Window &window, Serial request) -> DesktopResult {
    return window.request_file_chooser(request, {
        .title = "Open notes"_Str, .multiple = true
    });
}
```

Menu IDs are stable application values. A default item is a separator. Use separators between actions, keep labels nonempty and use at most 256 entries. The last two item fields are `enabled` and `checked`. Set the tray again to replace its contents. Shortcuts accept A–Z and Space with Control, Alt or Meta, optionally with Shift.

Call `window.show_notification(4, { "Saved"_Str, "Notes are up to date"_Str })` for a plain text notification. On Windows the Shell call returns synchronously. A window owns one notification icon. A new notification replaces the previous one on that window.

File drops and picker results leave URI escaping intact. Apply the application's file access and format checks before loading anything. A Windows share can produce a UNC file URI. Linux accepts local file URI lists and rejects malformed batches. Drop batches are limited to 4096 entries and 1 MiB of URI data. There is no outgoing drag operation.

## Window context menus

Use `desktop.menu(event.position, rstd::move(menu))` for a native popup. Direct callers can use `window.show_native_menu(request, event.position, menu)`. On Linux the host draws the menu with VecText on a separate surface that can extend beyond the parent. Wayland uses an `xdg_popup` anchored to the parent. X11 uses an override-redirect menu window. Both follow the parent lifetime, including when using [multiple windows](windows.md).

Open the menu from the input handler. Wayland uses the initiating input serial for a grab when available. Without a usable serial, a keyboard-focused window can still show an ungrabbed popup. Missing input support returns `Unsupported`. Wait for configuration before opening the menu. A second menu on the same window returns `Busy` while the first is pending.

For one path across all three platforms, import `vui.host.menu` and `vui.compose`. Keep a `WindowMenu` constructed with the window's state graph. Bind `compose::on_context_menu` to call `menu.show(window, request, event.position, commands())`. Use the window position from `ContextMenuRequest`, including keyboard requests. Mount the overlay once at the window root. It supplies the in-window fallback when the host returns `Unsupported`.

```cpp
auto root_with_menu(compose::CompositionContext &scope, compose::Element body,
                    const WindowMenu &menu, compose::Action<void(DesktopEvent)> dispatch)
    -> compose::Element {
    auto current = scope.read(menu.value()).unwrap();
    auto overlay = menu.overlay(current.value(), rstd::move(dispatch));
    return compose::window_popup_host(rstd::move(body), { rstd::move(overlay) });
}
```

Native results arrive in the desktop queue. The Compose popup calls the supplied dispatcher with the same `MenuAction` payload. Route both to the same action handler. The popup uses content width, viewport constraints, focus navigation and outside or Escape dismissal.

## Platform details

| Platform | Tray and menu | Shortcuts and notifications | File drop |
| --- | --- | --- | --- |
| Linux | StatusNotifierItem and DBusMenu require a watcher. The icon is a theme name. Window menus use Wayland or X11 popups. | GlobalShortcuts and Notification portals. The desktop can ask for permission or change the preferred trigger. | Wayland data device or X11 Xdnd |
| Windows | Shell notification area and Win32 popup menus. The icon name selects an EXE resource with a window or system fallback. | RegisterHotKey and Shell balloon notifications. Tray title, notification title and body allow 127, 63 and 255 UTF-16 code units respectively. | WM_DROPFILES |
| macOS | NSStatusItem and NSMenu. A named image, system symbol or the title represents the item. Right-click or Control-click opens its menu. | Carbon hot keys and UserNotifications. Notifications require an app bundle with a bundle identifier and user permission. | AppKit file URLs |

## Desktop requests

Query `window.desktop_capabilities()` after opening the window. It describes the backend and application environment. Permission prompts, missing system services and user cancellation can still affect the result. For tray registration, shortcut registration, sending and withdrawing notifications, check `capabilities.completes_with_event(service)` before waiting for a `Service` event. Always handle immediate errors.

| DesktopAction | Linux | Windows | macOS |
| --- | --- | --- | --- |
| `Account(reason)` | Portal ID, display name and optional avatar URI | User SID and account name | Login and full name |
| `Screenshot(false)` | Desktop portal | Virtual desktop | Display containing the window, macOS 14+ |
| `Screenshot(true)` | Interactive portal | Unsupported | Unsupported |
| `PrintFile(title, path)` | Print dialog | Confirm sending a local PDF to its registered print handler | Print panel, macOS 14+ |
| `Print(title, pdf)` | PDF bytes | Unsupported | PDF bytes, macOS 14+ |
| `Inhibit(flags, reason)` | Idle, suspend, logout, user switching | Idle and suspend | Idle and suspend |
| `Device(device)` | Camera, microphone, speakers | Unsupported | Camera and microphone with usage descriptions |
| `Location(options)` | Portal session | WinRT Geolocator in a foreground window | Core Location with usage descriptions |

Use `DesktopInhibit::Idle` to keep the display awake and `DesktopInhibit::Suspend` to prevent automatic sleep. Combine flags with `|` and check that `(caps.inhibit_flags & flags) == flags`. An `Inhibited` update marks the start of the hold. Release it with `cancel_desktop_request(id)`. Location emits `LocationStarted` and then fixes. Requested accuracy, distance in meters and time in seconds are hints to the provider. Windows supports one active location request per window. Start it from the foreground window so the system can ask for permission.

### Direct request lifetime

Use one nonzero ID per outstanding operation on a window. File choosers, URI requests, menus and `Window::request_desktop` share this ID space. An immediate error means no operation started. After successful submission, match `DesktopEvent::Update` by request ID. The final `DesktopUpdate::Finished` reports success, cancellation or failure. Keep the ID reserved until that event arrives. Closing the window ends delivery and releases live sessions.

```cpp
auto caps = window.desktop_capabilities();
if (caps.screenshot) {
    auto started = window.request_desktop(id, DesktopAction::Screenshot(false));
    if (!started)
        finish(started);
}
```

```cpp
for (const auto &event : events.desktop) {
    if (!event.is_Update() || event.request_id() != id)
        continue;
    const auto &update = event.as_Update().update;
    if (update.is_Screenshot())
        show_uri(update.as_Screenshot().uri.as_str());
    if (update.is_Finished())
        finish(update.as_Finished().result);
}
```

Use `local_file_path(uri)` to decode local file URIs once. Remote authorities, malformed escapes and encoded NUL bytes are rejected. Windows requires a drive-rooted path and rejects UNC paths. Windows and macOS produce temporary screenshot files. The application is responsible for files once delivered. Open them only on explicit user action. A successful print submission means the system accepted the job.

## Gallery

Run `lito run -p vui-gallery -- --desktop` from `examples`. The page is called **Portals** on Linux and **Services** on Windows and macOS. The `--portals` flag also opens this page. Controls follow the capabilities of the current window.

| Group | What to try |
| --- | --- |
| Files | Choose files, a directory or a save target. Enable file drops. Open, reveal or print the first selection. Open a URI. Selecting a save target only returns a URI. |
| Desktop | Send or withdraw a notification, register a shortcut, add a tray icon, right-click the menu card or watch appearance changes. |
| Capture | Request a screenshot, open the returned file or hold an inhibition until leaving the tab. |
| Access | Request account details, device access or location updates. Leaving the tab ends location updates. |

On macOS, run `sh gallery/macos/bundle.sh /path/to/vui-gallery` from `examples` to create a locally signed **Vui Gallery.app** beside the executable. The bundle supplies a notification identity and privacy descriptions. Launch the app on a Mac with the required graphics runtime. For your own application, include `NSCameraUsageDescription`, `NSMicrophoneUsageDescription`, `NSLocationUsageDescription` and `NSLocationWhenInUseUsageDescription` for the corresponding features.

### Linux extensions

The Linux backend uses the session bus and the installed portal services. The Camera portal handles camera authorization. The older Device portal may be unavailable for microphones and speakers. The example web launcher creates a persistent desktop entry. Use **Uninstall** to remove it.

A screen sharing update includes stream metadata and an owned PipeWire remote. Gallery uses `gst-launch-1.0` with `pipewiresrc`, `videoconvert` and `autovideosink` for a live preview. It closes the session when the preview exits or you leave Capture.

`ShortcutBinding` reports the assigned trigger and `ShortcutReleased` reports key release. `configure_global_shortcut` opens shortcut settings. Use `NotificationAction` for clicks and replies. Linux also accepts `request_portal` and the `PortalAction`, `PortalDevice` and `PortalUpdate` type aliases.
