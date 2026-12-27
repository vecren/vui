# Async work on the UI thread

In a native application, start work from the thread that owns the
`UiSession`. The native host drives local tasks before input and composition.
Waiting for a timer, another task or an asynchronous read lets the window
process other events. Keep each piece of work between waits short.

## Tie a task to a component

Use `launched_effect` inside a Compose function. The following example shows a
hint if a request takes more than 150 ms. Removing the component or changing
`request` cancels the old timer.

```cpp
import vui.compose;
import rstd;
using namespace rstd::prelude;
namespace cx = vui::compose;

[[vui::compose]]
auto show_hint(unsigned request) -> bool {
    auto visible = cx::state(false);
    cx::launched_effect({ request }, [visible]() -> coro<void> {
        visible.set(false).unwrap();
        co_await rstd::async::sleep(rstd::time::Duration::from_millis(u64(150)));
        visible.set(true).unwrap();
    });
    return visible.get();
}
```

The effect starts after a successful commit. An unchanged key keeps the
existing task, even if it has finished. A rejected composition leaves that
task alone. Closing the composition or session cancels its effects.
Include every value that should restart the operation in the keys. Capture
state handles and owned inputs by value. Composition contexts and references
to local variables expire when the function returns.

Use `produce_state` for a producer that already delivers values through a
`UiSender`. Its receiver belongs to the composition.

## Choose where the task runs

| Entry point | Where it runs | Typical use |
| --- | --- | --- |
| `session.spawn_local(task)` | UI thread | Wait for I/O and update UI state |
| `session.spawn(task)` | Background runtime | Work with owned data away from the UI |
| `rstd::async::spawn_blocking(fn)` | Blocking pool of the current runtime | Open a file or call a synchronous library |

Vui creates the local and background runtimes independently on first use.
Use `spawn_local_with` and `spawn_with` for capturing coroutine lambdas so
the runtime keeps the closure alive. Each session entry point returns a
`Result` containing a join handle. Await the handle to collect the result,
call `abort()` to request cancellation, or wrap it in
`rstd::async::AbortOnDropHandle<T>`. Dropping a plain handle lets the task
continue. Session shutdown stops both runtimes. A blocking call already in
progress can delay shutdown.

For work started on the UI thread, awaiting a background job from a local
task keeps UI state in the local task. If a background task needs to run a
short callback on the UI thread, obtain the executor before launching it.

```cpp
auto ui = session.ui_executor().unwrap();
auto job = session.spawn_with([ui = rstd::move(ui)]() -> coro<void> {
    auto worker = rstd::thread::current_id();
    if (!co_await ui)
        co_return;
    // This segment runs on the UI thread.
    rstd::io::println("UI thread {}", rstd::thread::current_id() != worker);
    co_await rstd::async::sleep(rstd::time::Duration::from_millis(u64(50)));
    // The timer resumes on the background runtime.
    if (!co_await ui)
        co_return;
    rstd::io::println("Back on the UI thread");
});
```

The executor uses the session's FIFO delivery queue. A full or closed queue
can reject a job. Only access UI objects after a successful switch and while
their owners are alive. A session can outlive a component. Use a component
effect or a scoped sender when work belongs to a component. Captures of a
background task must also be safe to destroy off the UI thread.

## Read a file

Run `lito run -p vui-async` from `vui/examples`. The window reads the first
four bytes of its executable. Press **Read again** to restart the effect.

The example opens the file on the blocking pool, then moves the file
descriptor into an owned completion source. Given an open `rstd::fs::File`,
the local coroutine can read it directly.

```cpp
auto source = rstd::async::CompletionSource::file(rstd::move(file).into_owned_fd());
auto bytes = co_await rstd::async::IoOperation::read_at(source, usize(4), u64(0));
auto closed = co_await rstd::move(source).release();
```

Check both results and the number of bytes transferred. Synchronous
`rstd::fs` calls still block their caller. On Linux, rstd can use `io_uring`
for supported operations and provides a fallback for file reads.
After the first local turn, `session.local_wait().io_uring` reports whether
the local poller has a ring. It does not report which backend a particular
operation used. Set `RSTD_ASYNC_DISABLE_IO_URING=1` before starting the
process to exercise the fallback.

## Drive a custom native host

`vui::host::Application` already drives local tasks. A custom host using a
bare `UiSession` calls `session.poll_local()` once before `session.advance()`
on each iteration, outside any session callback. Read `session.local_wait()`
again before sleeping, since an update may have started another task.

- If `immediate` is set, run the next iteration without sleeping.
- On Linux, watch `wait_fd` for readability alongside window events. The
  descriptor is borrowed. Only rstd drains and closes it.
- Without a combined wait, cap the sleep duration while `active` is set.
  Vui's native runner uses 8 ms for this case.

The local runtime uses `Runtime::turn()` to run a bounded batch of ready
tasks and poll I/O without blocking. Each call checks the owner thread and
rejects reentry. Avoid `block_on` inside the window loop. A coroutine that
runs for a long time without suspending can still stall input and rendering.
The browser host continues to use the browser event loop.

`vui::testing::UiTest::pump()` also runs one local turn.
`pump_until_idle()` drains immediately runnable work. It can return while a
task is waiting for I/O or a timer. Advancing the test's frame clock does
not advance rstd's timers.
