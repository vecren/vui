module vui.host:platform.win32.window;
import :platform.input;
import :desktop;
import :platform.win32.desktop;
import :platform.win32.ffi;
import :platform.win32.signal;
import :platform.win32.text;
import :display;
import :window;
import rstd;

namespace vui::host::detail {
using namespace rstd::prelude;
using namespace rstd::literals;

struct Win32Snapshot {
    Vec<InputEvent> input;
    Serial revision {}, dropped {};
    rstd::uint32_t width {}, height {}, dpi { 96 };
    bool redraw {}, close_requested {}, minimized {};
    bool maximized {};
    CornerRadii corners;
    Vec<DesktopEvent> desktop;
};

class Win32Window {
    struct State {
        InputQueue input;
        InputTraceSource trace;
        NativeInputClock clock;
        Serial received_clock { new_session() }, revision {}, dropped {};
        rstd::uint32_t width {}, height {}, dpi { 96 };
        rstd::uint32_t minimum_width {}, minimum_height {};
        Vec<WindowChromeRegion> chrome_regions;
        Serial chrome_generation {};
        unsigned surrogate {};
        Option<WindowTransparency> transparency;
        bool ready {}, opened {}, redraw {}, close_requested {}, minimized {}, tracing {}, fullscreen {},
            maximized {}, active { true };
    };
    using DesktopResult = Result<empty, DesktopPortalError>;
    using DesktopOperation = dyn<rstd::FnMut<DesktopResult(Win32Desktop &)>>;
    struct DesktopCall {
        mut_ref<DesktopOperation> operation;
        DesktopResult result { Err(DesktopPortalError::Failed) };
    };
    struct Command {
        enum class Kind {
            Synchronize,
            Desktop,
            Deactivate,
            Resize,
            MinimumSize,
            Fullscreen,
            TextInput,
            Capture,
            Minimize,
            Restore,
            Maximize
        } kind;
        ffi::HANDLE done {};
        int x {}, y {};
        bool enabled {}, succeeded {};
        Option<TextInputState> *text {};
        DesktopCall *desktop {};
        NativeTextInputResult text_result { NativeTextInputResult::Failed };
    };
    static void text_event(void *sink, InputEvent event);
    rstd::sync::Mutex<State> state_;
    Win32Desktop desktop_;
    Win32Text text_ { this, text_event };
    rstd::sync::Mutex<Command *> pending_command_ { nullptr };
    Vec<wchar_t> title_;
    ffi::HANDLE ready_ {}, thread_ {};
    Win32Signal changed_;
    ffi::HWND window_ {};
    ffi::HINSTANCE instance_ {};
    ffi::DWORD thread_id_ {};
    unsigned client_buttons_ {};
    Point mouse_position_ {};
    bool tracking_mouse_ {}, hovering_maximize_ {}, input_capture_ {}, releasing_capture_ {}, maximize_pressed_ {};
    WindowDecoration decoration_ { WindowDecoration::System };
    Scalar client_corner_radius_ {};
    bool request_alpha_ {}, alpha_available_ {}, alpha_enabled_ {};
    ffi::WINDOWPLACEMENT windowed_placement_ {};
    ffi::LONG_PTR windowed_style_ {};
    rstd::uint32_t initial_width_ {}, initial_height_ {};
    static constexpr wchar_t class_name_[] = L"vui.host.Win32Window";

    void changed(State &state) {
        state.redraw = true;
        changed_.notify();
    }
    void emit(State &state, InputEvent event, bool native_time = false);
    void mouse_move(ffi::POINT cursor, bool entered);
    void mouse_leave();
    static auto modifiers() -> Modifiers;
    static auto key(ffi::WPARAM value) -> Key;
    auto adjust_frame(ffi::RECT &bounds, rstd::uint32_t dpi) const -> bool;
    auto transparency_for_frame(const State &state) const -> WindowTransparency;
    auto full_client_area(const State &state) const -> bool;
    auto full_client_area() const -> bool { return full_client_area(*state_.lock().unwrap()); }
    auto hit_test(ffi::HWND window, ffi::POINT position) -> ffi::LRESULT;
    auto corners(const State &state) const -> CornerRadii;
    void apply_presentation_alpha(bool enabled);
    auto update_mouse_capture(ffi::HWND window) -> bool;
    auto clear_mouse_requests() -> bool;
    void cancel_mouse_sequence();
    void reconcile_mouse_buttons(ffi::HWND window, ffi::WPARAM held);
    void command(Command &value);
    void text(State &state, unsigned value);
    auto message(ffi::HWND window, ffi::UINT message, ffi::WPARAM wparam, ffi::LPARAM lparam) -> ffi::LRESULT;
    static auto __stdcall window_proc(ffi::HWND window, ffi::UINT message, ffi::WPARAM wparam, ffi::LPARAM lparam)
        -> ffi::LRESULT;
    static auto __stdcall thread_main(void *data) -> ffi::DWORD;

  public:
    Win32Window() = default;
    Win32Window(const Win32Window &) = delete;
    auto operator=(const Win32Window &) -> Win32Window & = delete;
    ~Win32Window();
    auto open(const char *title, rstd::uint32_t width, rstd::uint32_t height, WindowDecoration decoration,
              Scalar client_corner_radius, bool request_alpha) -> bool;
    auto decoration() const -> WindowDecoration { return decoration_; }
    auto alpha_available() const -> bool { return alpha_available_; }
    auto actual_transparency() const -> Option<WindowTransparency> { return state_.lock().unwrap()->transparency; }
    auto set_chrome_regions(slice<WindowChromeRegion> regions, Serial generation) const -> Result<empty, WindowActionError>;
    auto handle() const -> ffi::HWND { return window_; }
    auto instance() const -> ffi::HINSTANCE { return instance_; }
    auto desktop() const -> const Win32Desktop & { return desktop_; }
    auto changed_signal() const -> const Win32Signal & { return changed_; }
    auto thread_handle() const -> ffi::HANDLE { return thread_; }
    auto alive() const -> bool { return thread_ && state_.lock().unwrap()->opened && ffi::WaitForSingleObject(thread_, 0) == ffi::WAIT_TIMEOUT; }
    auto snapshot() const -> Win32Snapshot;
    auto view() const -> Win32Snapshot;
    void tracing(bool enabled) const {
        auto state = state_.lock().unwrap();
        state->tracing = enabled;
    }
    auto execute(Command::Kind kind, int x = 0, int y = 0, bool enabled = false, Option<TextInputState> *text = nullptr,
                 NativeTextInputResult *text_result = nullptr, DesktopCall *desktop = nullptr) const -> bool;
    template <class F>
    auto run_desktop(F operation) const -> Result<empty, DesktopPortalError> {
        DesktopCall call { DesktopOperation::from_ref(operation) };
        if (!execute(Command::Kind::Desktop, 0, 0, false, nullptr, nullptr, &call))
            return Err(DesktopPortalError::Failed);
        return rstd::move(call.result);
    }
    auto synchronize() const -> bool { return execute(Command::Kind::Synchronize); }
    auto deactivate() const -> bool { return execute(Command::Kind::Deactivate); }
    auto resize(int width, int height) const -> bool { return execute(Command::Kind::Resize, width, height); }
    auto set_minimum_size(int width, int height) const -> bool { return execute(Command::Kind::MinimumSize, width, height); }
    auto set_fullscreen(bool enabled) const -> bool { return execute(Command::Kind::Fullscreen, 0, 0, enabled); }
    auto set_text_input(Option<TextInputState> value) const -> NativeTextInputResult {
        NativeTextInputResult result { NativeTextInputResult::Failed };
        return execute(Command::Kind::TextInput, 0, 0, false, &value, &result) ? result : NativeTextInputResult::Failed;
    }
    auto fullscreen() const -> bool {
        auto state = state_.lock().unwrap();
        return state->fullscreen;
    }
    auto minimum_size() const -> Size {
        auto state = state_.lock().unwrap();
        return { Scalar(state->minimum_width), Scalar(state->minimum_height) };
    }
    auto capture(bool enabled) const -> bool { return execute(Command::Kind::Capture, 0, 0, enabled); }
    void set_presentation_alpha(bool enabled) const {
        (void)ffi::SendMessageW(window_, ffi::msg_presentation_alpha, enabled, 0);
    }
    auto minimize() const -> bool { return execute(Command::Kind::Minimize); }
    auto restore() const -> bool { return execute(Command::Kind::Restore); }
    auto set_maximized(bool enabled) const -> bool { return execute(Command::Kind::Maximize, 0, 0, enabled); }
};
}
