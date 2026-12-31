module vui.host:platform.x11.window;
import :platform.linux.ffi;
import :platform.linux.chrome;
import :platform.linux.menu;
import :platform.x11.popup;
import :platform.input;
import :platform.x11.connection;
import :platform.x11.input;
import :platform.x11.clipboard;
import :platform.x11.clipboard_owner;
import :platform.x11.state;
import :platform.x11.displays;
import :platform.x11.ffi.xlib;
import :platform.xkb;
import :platform.x11.text;
import :desktop;
import :window;
import :platform.window_owner;
import vvk;
import vui.render;
import rstd.dlopn;

namespace vui::host::detail {
using namespace rstd::prelude;

enum class X11WindowError { State,
                            InvalidSize,
                            Connection,
                            Window,
                            Protocol };

class X11Window {
    friend struct X11TextTest;
    friend struct X11ConnectionTest;
    friend struct X11InputTest;
    X11Connection connection_;
    X11Text text_ { this, [](void *data, InputEvent event) {
                       static_cast<X11Window *>(data)->emit(rstd::move(event));
                   },
                    [](void *data) {
                        ++static_cast<X11Window *>(data)->dropped_input_;
                    } };
    NativeInputClock native_clock_;
    X11Input xi_ { this, [](void *data, InputEvent event) {
                      static_cast<X11Window *>(data)->emit(rstd::move(event));
                  },
                   [](void *data) {
                       ++static_cast<X11Window *>(data)->dropped_input_;
                   },
                   native_clock_ };
    X11Clipboard clipboard_ {
        this, [](void *data, InputEvent event) {
            static_cast<X11Window *>(data)->emit(rstd::move(event));
        }
    };
    X11ClipboardOwner clipboard_owner_;
    X11State state_;
    X11Displays displays_;
    Vec<ffi::pollfd> pollfds_;
    Vec<X11InternalConnection> poll_connections_;
    ffi::XlibAppearance appearance_;
    ffi::Colormap colormap_ {};
    ffi::Window window_ {};
    // Set when the window is created inside a foreign window (XEmbed-style embedding).
    ffi::Window parent_ {};
    Option<Box<X11Popup>> popup_;
    auto popup_event(const ffi::XEvent &event) -> bool;
    void destroy_popup();
    auto paint_popup() -> bool;
    ffi::Atom protocols_ {}, delete_window_ {}, supported_atom_ {}, state_atom_ {}, fullscreen_atom_ {};
    ffi::Atom maximized_horizontal_atom_ {}, maximized_vertical_atom_ {}, move_resize_atom_ {};
    ffi::Atom icon_atom_ {};
    ffi::Atom frame_extents_atom_ {};
    WindowDecoration decoration_policy_ { WindowDecoration::System };
    ClientShadow shadow_style_ { ClientShadow::Default };
    Scalar corner_radius_ {};
    Insets shadow_insets_;
    bool input_shape_ {}, transparent_ {}, constrained_ {}, focused_ {};
    rstd::sync::Mutex<Option<bool>> pending_transparency_;
    Vec<WindowChromeRegion> chrome_regions_;
    Serial chrome_generation_ {};
    Option<int> chrome_pointer_;
    CaptionGesture caption_;
    unsigned chrome_cursor_edges_ {}, applied_cursor_edges_ {};
    Option<PointerCursorState> pointer_cursor_;
    Option<CursorShape> applied_control_cursor_;
    Option<rstd::dlopn::Library> cursor_library_;
    using LoadCursor = ffi::Cursor (*)(ffi::Display *, const char *);
    LoadCursor load_cursor_ {};
    bool cursor_library_checked_ {};
    rstd::uint32_t width_ {}, height_ {};
    rstd::uint32_t minimum_width_ {}, minimum_height_ {};
    rstd::uint64_t revision_ {};
    bool close_requested_ {};
    bool detectable_repeat_ {}, pointer_grabbed_ {}, pressed_[256] {};
    InputQueue input_;
    InputTraceSource input_trace_;
    bool trace_input_ {};
    Serial dropped_input_ {}, sample_clock_ { new_session() };

    void emit(InputEvent input);
    auto content_insets() const -> Insets;
    auto content_point(Point native) const -> Point;
    void update_appearance();
    void update_input_region();
    void update_minimum_hint();
    void set_focused(bool focused);
    auto request_wm_state(bool enabled, ffi::Atom first, ffi::Atom second = 0) -> bool;
    auto resize_edges(Point position) const -> unsigned;
    void update_chrome_cursor(unsigned edges);
    void update_pointer_cursor();
    auto load_control_cursor(CursorShape shape) -> ffi::Cursor;
    auto send_move_resize(Point root, long direction) -> bool;
    auto ungrab_pointer(int device) -> bool;
    auto begin_move_resize(Point root, long direction, int device) -> bool;
    auto caption_at(Point position) const -> bool;
    void cancel_caption();
    auto chrome_motion(Point position, Point root, int device, bool held) -> bool;
    auto chrome_button(Point position, Point root, int device, bool pressed, rstd::uint32_t time) -> bool;
    auto native_time(rstd::uint32_t value) -> SampleTime;
    void expire_clipboard() {
        clipboard_.expire();
        clipboard_owner_.expire();
    }
    static auto modifiers(unsigned state) -> Modifiers {
        return { bool(state & ffi::ShiftMask), bool(state & ffi::ControlMask), bool(state & ffi::Mod1Mask), bool(state & ffi::Mod4Mask) };
    }

    auto fail(X11WindowError error) -> Result<empty, X11WindowError> {
        close();
        return Err(error);
    }

  public:
    X11Window() = default;
    X11Window(const X11Window &) = delete;
    auto operator=(const X11Window &) -> X11Window & = delete;
    ~X11Window() { close(); }

    auto open(const char *title, rstd::uint32_t width, rstd::uint32_t height, const char *display = nullptr,
              WindowDecoration decoration = WindowDecoration::System, const char *app_id = nullptr,
              ClientShadow shadow = ClientShadow::Default, Scalar corner_radius = 0,
              WindowTransparency transparency = WindowTransparency::Default, WindowIcon icon = {},
              ffi::Window parent = 0)
        -> Result<empty, X11WindowError>;
    void set_icon(const WindowIcon &icon, const gpu::Renderer *renderer = nullptr);
    auto embedded() const -> bool { return parent_ != 0; }
    // Embedded windows do not get focus from a window manager; take it on press.
    void focus_embedded(rstd::uint32_t time);
    auto resize(rstd::uint32_t width, rstd::uint32_t height) -> Result<empty, X11WindowError>;
    auto set_minimum_size(rstd::uint32_t width, rstd::uint32_t height) -> Result<empty, X11WindowError>;
    auto position() const -> Option<Point>;
    auto set_position(int x, int y) -> Result<empty, X11WindowError>;
    auto fullscreen() const -> Option<bool> { return window_ ? state_.active() : None<bool>(); }
    auto fullscreen_supported() const -> Option<bool> { return window_ ? state_.supported() : None<bool>(); }
    auto minimized() const -> Option<bool> { return window_ ? state_.minimized() : None<bool>(); }
    auto minimize() -> bool;
    auto restore() -> bool;
    auto request_activation(ref<str> token) -> Result<empty, WindowActionError>;
    auto set_fullscreen(bool enabled) -> bool;
    auto decoration() const -> Option<WindowDecoration> {
        return window_ && decoration_policy_ == WindowDecoration::System ? Some(WindowDecoration(decoration_policy_))
                                                                         : None<WindowDecoration>();
    }
    auto wants_alpha() const -> bool { return colormap_ != 0; }
    auto client_transparency() const -> WindowTransparency {
        return transparent_ ? WindowTransparency::Transparent : WindowTransparency::Opaque;
    }
    void configure_presentation(bool transparent);
    void composite_alpha_changed(VkCompositeAlphaFlagBitsKHR alpha);
    auto surface_info() const -> SurfaceInfo;
    auto buffer_extent() const -> VkExtent2D { return window_ ? VkExtent2D { width_, height_ } : VkExtent2D {}; }
    auto set_chrome_regions(slice<WindowChromeRegion> regions, Serial generation) -> Result<empty, WindowActionError>;
    auto maximize_supported() const -> Option<bool> { return window_ ? state_.maximize_supported() : None<bool>(); }
    auto maximized() const -> Option<bool> { return window_ ? state_.maximized() : None<bool>(); }
    auto set_maximized(bool enabled) -> Result<empty, WindowActionError>;
    auto capture(bool enabled) -> NativeCaptureResult;
    void set_pointer_cursor(Option<PointerCursorState> state);
    auto set_text_input(Option<TextInputState> state) -> NativeTextInputResult;
    auto dispatch(bool bounded = false) -> Result<empty, X11WindowError>;
    auto synchronize() -> Result<empty, X11WindowError>;
    auto show_native_menu(Serial request, Point position, const NativeMenu &menu) -> DesktopResult;
    auto menu_request_pending(Serial request) const -> bool { return popup_ && (*popup_)->request == request; }
    auto cancel_native_menu(Serial request) -> bool;
    void take_menu_events(Vec<DesktopEvent> &out);
    void prepare_wait_group(Vec<ffi::pollfd> &fds, Index &timeout);
    auto take_close_request() -> bool { return rstd::exchange(close_requested_, false); }
    auto wait_for_events(Index milliseconds, int wake_fd, int runtime_fd, Serial observed_display_revision, bool &redraw)
        -> Result<empty, gpu::Error>;
    static auto surface_extension() -> const char *;
    static auto create_surface(const vvk::Instance &instance, const WindowOwner<X11Window> &native)
        -> Result<gpu::NativeSurface, gpu::Error>;
    void deactivate();
    void close();
    auto display() const -> ffi::Display * { return connection_.display(); }
    auto api() const -> const ffi::XlibDispatch & { return connection_.api(); }
    auto pending() const -> bool { return display() && api().XPending(display()) > 0; }
    auto fd() const -> int { return display() ? api().XConnectionNumber(display()) : -1; }
    void flush() {
        if (display())
            api().XFlush(display());
    }
    auto set_file_drop(bool enabled) -> bool {
        if (enabled && (!window_ || clipboard_owner_.fd() < 0 || clipboard_owner_.failed()))
            return false;
        clipboard_.set_file_drop(enabled);
        return true;
    }
    void take_file_drops(Vec<DesktopEvent> &out) { clipboard_.take_file_drops(out); }
    auto request_clipboard(Serial id, ClipboardRead read = ClipboardRead::Text) -> Result<empty, ClipboardError> {
        if (!input_.can_reserve(clipboard_.pending()))
            return Err(ClipboardError::Limit);
        return clipboard_.request(id, read);
    }
    auto write_clipboard(ref<str> text) -> Result<empty, ClipboardError> { return clipboard_owner_.write(text); }
    auto dispatch_state() -> bool;
    void dispatch_displays() { displays_.dispatch(); }
    auto displays() const -> DisplaySnapshot { return displays_.snapshot(); }
    auto display_revision() const -> Serial { return displays_.revision(); }
    auto window() const -> ffi::Window { return window_; }
    auto close_requested() const -> bool { return close_requested_; }
    auto width() const -> rstd::uint32_t;
    auto height() const -> rstd::uint32_t;
    auto minimum_size() const -> Size { return { Scalar(minimum_width_), Scalar(minimum_height_) }; }
    auto revision() const -> rstd::uint64_t { return revision_; }
    auto has_input() const -> bool { return (popup_ && (*popup_)->menu.done()) || !input_.is_empty() || dropped_input_ != 0 || clipboard_.has_file_drops(); }
    void set_input_tracing(bool enabled) { trace_input_ = enabled; }
    auto take_input() -> Vec<InputEvent> { return input_.take(); }
    auto take_dropped_input() -> Serial { return rstd::exchange(dropped_input_, Serial {}); }
};
} // namespace vui::host::detail
