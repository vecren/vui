module vui.host:platform.win32.signal;
import :platform.win32.ffi;
import vui;
import rstd;
using namespace rstd::prelude;

namespace vui::host::detail {
class Win32Signal {
    rstd::sync::Mutex<Option<FrameWaker>> interrupt_ { None<FrameWaker>() };

    void arm(const FrameWaker &wake) const { *interrupt_.lock().unwrap() = Some(FrameWaker(wake)); }
    void disarm() const { *interrupt_.lock().unwrap() = None(); }

  public:
    ffi::HANDLE event {};
    Win32Signal() = default;
    explicit Win32Signal(ffi::HANDLE handle) : event(handle) {}
    ~Win32Signal() {
        if (event)
            ffi::CloseHandle(event);
    }
    auto notify() const -> bool {
        if (!ffi::SetEvent(event))
            return false;
        auto interrupt = interrupt_.lock().unwrap()->take();
        if (interrupt)
            interrupt->request();
        return true;
    }

    struct Source {
        const Win32Signal &changed, &wake;
        ffi::HANDLE thread;
    };

    template <class Park>
    static auto wait_any(slice<Source> sources, ffi::DWORD timeout, Option<FrameWaker> interrupt, Park park) -> bool {
        if (!interrupt && sources.len() <= usize(ffi::wait_capacity / 3)) {
            ffi::HANDLE events[ffi::wait_capacity];
            ffi::DWORD count {};
            for (const auto &source : sources) {
                events[count++] = source.changed.event;
                events[count++] = source.wake.event;
                events[count++] = source.thread;
            }
            return ffi::WaitForMultipleObjects(count, events, false, timeout) != ffi::WAIT_FAILED;
        }

        // Use the same one-shot interruption for IOCP and groups exceeding MAXIMUM_WAIT_OBJECTS.
        ffi::HANDLE combined {};
        if (!interrupt) {
            combined = ffi::CreateEventW(nullptr, true, false, nullptr);
            if (!combined)
                return false;
            interrupt = Some(FrameWaker::make([signal = rstd::sync::Arc<Win32Signal>::make(combined)] {
                return signal->notify() ? FrameWakeResult::Queued : FrameWakeResult::Failed;
            }));
        }
        bool pending {}, failed {};
        for (const auto &source : sources) {
            // Arm before checking to avoid losing a notification between the probe and the wait.
            source.changed.arm(*interrupt);
            source.wake.arm(*interrupt);
            ffi::HANDLE events[] { source.changed.event, source.wake.event, source.thread };
            auto result = ffi::WaitForMultipleObjects(3, events, false, 0);
            pending |= result != ffi::WAIT_TIMEOUT;
            failed |= result == ffi::WAIT_FAILED;
        }
        if (!pending)
            failed = combined ? ffi::WaitForSingleObject(combined, timeout) == ffi::WAIT_FAILED : !park();
        for (const auto &source : sources) {
            source.changed.disarm();
            source.wake.disarm();
        }
        return !failed;
    }

    template <class Park>
    static auto wait(const Win32Signal &changed, const Win32Signal &wake, ffi::HANDLE thread, ffi::DWORD timeout,
                     const Option<FrameWaker> &interrupt, Park park) -> bool {
        Source source[] { { changed, wake, thread } };
        return wait_any(slice<Source>::from_array(source), timeout, interrupt ? Some(FrameWaker(*interrupt)) : None<FrameWaker>(), park) &&
               ffi::WaitForSingleObject(thread, 0) == ffi::WAIT_TIMEOUT;
    }
};
} // namespace vui::host::detail
