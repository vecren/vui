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

    template <class Park>
    static auto wait(const Win32Signal &changed, const Win32Signal &wake, ffi::HANDLE thread, ffi::DWORD timeout,
                     const Option<FrameWaker> &interrupt, Park park) -> bool {
        ffi::HANDLE events[] { changed.event, wake.event, thread };
        if (interrupt) {
            // Arm before checking the events so a notification cannot slip past the IOCP wait.
            changed.arm(*interrupt);
            wake.arm(*interrupt);
        }
        auto waited = ffi::WaitForMultipleObjects(3, events, false, interrupt ? 0 : timeout);
        if (interrupt) {
            const bool ready = waited != ffi::WAIT_TIMEOUT || park();
            changed.disarm();
            wake.disarm();
            if (!ready || ffi::WaitForSingleObject(thread, 0) != ffi::WAIT_TIMEOUT)
                return false;
        }
        return waited != ffi::WAIT_FAILED && waited != ffi::WAIT_OBJECT_0 + 2;
    }
};
} // namespace vui::host::detail
