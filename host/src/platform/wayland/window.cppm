module vui.host:platform.wayland.window;
import :platform.wayland.connection;
import :platform.wayland.ffi;
import :platform.wayland.input;
import :platform.wayland.popup;
import :platform.wayland.resize_border;
import :platform.linux.chrome;
import :platform.linux.ffi;
import :desktop;
import :display;
import :window;
import :platform.window_owner;
import vui.render;
import vvk;
import rstd;

namespace vui::host::detail {
using namespace rstd::prelude;

enum class WaylandWindowError { State,
                                InvalidSize,
                                Connection,
                                Surface,
                                Listener,
                                Protocol };

class WaylandWindow {
    friend struct WaylandWindowTest;
    WaylandConnection connection_;
    Option<Box<WaylandPopup>> popup_;
    void clear_popup();
    ffi::wl_surface *surface_ {};
    ffi::wl_callback *frame_signal_ {};
    ffi::wl_callback *resize_frame_ {};
    Serial frame_signal_token_ {};
    bool frame_signal_ready_ {};
    struct FramePacing {
        ffi::wl_callback *callback {};
        Serial generation {}, opportunity {};
        bool rejected {}, failed {};
    };
    mutable rstd::sync::Mutex<FramePacing> frame_pacing_;
    ffi::xdg_surface *xdg_ {};
    ffi::xdg_toplevel *toplevel_ {};
    ffi::zxdg_exported_v2 *portal_export_ {};
    Option<String> portal_handle_;
    bool portal_export_failed_ {};
    ffi::zxdg_toplevel_decoration_v1 *decoration_ {};
    rstd::uint32_t decoration_mode_ {};
    WindowDecoration decoration_policy_ { WindowDecoration::System };
    ClientShadow shadow_style_ { ClientShadow::Default };
    Scalar client_corner_radius_ { default_client_corner_radius };
    Vec<WindowChromeRegion> chrome_regions_;
    Serial chrome_generation_ {};
    CaptionGesture caption_;
    rstd::uint32_t caption_serial_ {};
    rstd::uint32_t width_ {}, height_ {};
    rstd::uint32_t minimum_width_ {}, minimum_height_ {};
    rstd::uint32_t windowed_width_ {}, windowed_height_ {};
    ffi::wp_viewport *viewport_ {};
    ffi::wp_fractional_scale_v1 *fractional_ {};
    rstd::uint32_t scale_numerator_ { 120 };
    rstd::uint64_t revision_ {};
    bool configured_ {}, close_requested_ {}, fullscreen_ {}, mode_known_ {}, scale_failed_ {}, suspended_ {};
    bool maximized_ {}, activated_ {};
    rstd::uint32_t tiled_ {};
    Option<bool> minimize_capability_, maximize_capability_, menu_capability_;
    mutable rstd::sync::Mutex<WaylandResizeBorder> resize_border_;
    bool appearance_enabled_ {};
    rstd::sync::Mutex<Option<bool>> pending_transparency_;
    struct Appearance {
        rstd::int32_t width {}, height {};
        Scalar radius {};
        Option<Insets> insets;
        ffi::wp_viewport *viewport {};
        Scalar scale {};
        unsigned resize_edges {};
        auto operator==(const Appearance &) const -> bool = default;
    };
    Appearance prepared_appearance_;
    mutable rstd::sync::Mutex<Option<WaylandInputGeometry>> committed_geometry_;
    auto content_geometry() const -> Option<WaylandInputGeometry>;
    unsigned presented_resize_edges_ {};
    struct ConfigureAck {
        Serial generation;
        rstd::uint32_t serial;
        unsigned resize_edges;
    };
    rstd::sync::Mutex<Option<ConfigureAck>> appearance_ack_;
    bool configure_redraw_ {};
    struct Configure {
        rstd::uint32_t width {}, height {}, decoration_mode {};
        bool fullscreen {}, suspended {}, resizing {}, mode_known {}, maximized {};
        bool activated {};
        rstd::uint32_t tiled {};
        Option<bool> minimize_capability, maximize_capability, menu_capability;
    };
    struct Configuration {
        rstd::uint32_t serial;
        Configure state;
    };
    Configure incoming_;
    Option<Configuration> pending_;

    static auto pixels(rstd::uint32_t size, rstd::uint32_t numerator) -> rstd::uint64_t {
        return (rstd::uint64_t(size) * numerator + 60) / 120;
    }
    auto floating() const -> bool { return !fullscreen_ && !maximized_ && !tiled_; }
    auto manages_surface_geometry() const -> bool { return uses_client_appearance(); }
    auto allowed_resize_edges() const -> unsigned {
        return configured_ && !fullscreen_ && !maximized_ && !suspended_ ? all_resize_edges & ~tiled_ : 0;
    }
    auto valid_scale(rstd::uint32_t numerator, rstd::uint32_t width, rstd::uint32_t height) const -> bool {
        return numerator && pixels(width, numerator) && pixels(height, numerator) &&
               pixels(width, numerator) <= ~rstd::uint32_t {} && pixels(height, numerator) <= ~rstd::uint32_t {};
    }
    void mark_geometry_changed() {
        ++revision_;
        connection_.input().set_generation(revision_ + 1);
    }
    static void preferred_scale(void *data, ffi::wp_fractional_scale_v1 *, rstd::uint32_t numerator);
    ffi::wp_fractional_scale_v1_listener fractional_listener_ { preferred_scale };
    void setup_fractional();
    void update_scale();
    static void enter_output(void *data, ffi::wl_surface *, ffi::wl_output *output) {
        static_cast<WaylandWindow *>(data)->connection_.outputs().enter(output);
    }
    static void leave_output(void *data, ffi::wl_surface *, ffi::wl_output *output) {
        static_cast<WaylandWindow *>(data)->connection_.outputs().leave(output);
    }
    ffi::wl_surface_listener surface_output_listener_ { enter_output, leave_output };
    static void frame_done(void *data, ffi::wl_callback *callback, rstd::uint32_t);
    ffi::wl_callback_listener frame_listener_ { frame_done };
    static void paced_frame_done(void *data, ffi::wl_callback *callback, rstd::uint32_t);
    ffi::wl_callback_listener paced_frame_listener_ { paced_frame_done };
    static void clear_paced_frame(FramePacing &pacing);
    void reset_frame_pacing();
    static void resize_frame_done(void *data, ffi::wl_callback *callback, rstd::uint32_t);
    ffi::wl_callback_listener resize_frame_listener_ { resize_frame_done };
    void clear_resize_frame();
    void request_resize_frame();

    static void decoration_configure(void *data, ffi::zxdg_toplevel_decoration_v1 *, rstd::uint32_t mode) {
        static_cast<WaylandWindow *>(data)->incoming_.decoration_mode = mode;
    }
    ffi::zxdg_toplevel_decoration_v1_listener decoration_listener_ { decoration_configure };

    void apply_configure(bool pace = true);
    void apply_geometry(const Configure &);
    void prepare_appearance(SurfaceInfo info);
    static void configure(void *data, ffi::xdg_surface *, rstd::uint32_t serial);
    static void resize(void *data, ffi::xdg_toplevel *, rstd::int32_t width, rstd::int32_t height,
                       ffi::wl_array *states);
    static void request_close(void *data, ffi::xdg_toplevel *) {
        static_cast<WaylandWindow *>(data)->close_requested_ = true;
    }
    static void bounds(void *, ffi::xdg_toplevel *, rstd::int32_t, rstd::int32_t) {}
    static void capabilities(void *data, ffi::xdg_toplevel *, ffi::wl_array *values);
    auto resize_edges(ffi::wl_surface *surface, Point position, const WaylandInputGeometry *geometry) const
        -> unsigned;
    auto chrome_input(ffi::wl_seat *seat, ffi::wl_surface *surface, ChromeInput type, Point position,
                      const WaylandInputGeometry *geometry, PointerButton button, rstd::uint32_t serial,
                      rstd::uint32_t time) -> bool;

    ffi::xdg_surface_listener surface_listener_ { configure };
    ffi::xdg_toplevel_listener toplevel_listener_ { resize, request_close, bounds, capabilities };
    static void portal_handle(void *data, ffi::zxdg_exported_v2 *exported, const char *handle);
    ffi::zxdg_exported_v2_listener portal_handle_listener_ { portal_handle };
    void clear_portal_parent();

    auto fail(WaylandWindowError error) -> Result<empty, WaylandWindowError> {
        close();
        return Err(error);
    }

  public:
    WaylandWindow() = default;
    WaylandWindow(const WaylandWindow &) = delete;
    auto operator=(const WaylandWindow &) -> WaylandWindow & = delete;
    ~WaylandWindow() { close(); }

    auto open(const char *title, rstd::uint32_t width, rstd::uint32_t height, const char *display = nullptr,
              WindowDecoration decoration = WindowDecoration::System, ClientShadow shadow = ClientShadow::Default,
              Scalar client_corner_radius = default_client_corner_radius, const char *app_id = nullptr,
              WindowIcon icon = {}, bool presentation_feedback = false)
        -> Result<empty, WaylandWindowError>;
    void set_icon(WindowIcon icon, const gpu::Renderer *renderer = nullptr);
    auto request_activation(ref<str> token) -> Result<empty, WindowActionError>;
    auto portal_parent() -> Result<Option<String>, DesktopPortalError>;
    auto show_native_menu(Serial request, Point position, const NativeMenu &menu) -> DesktopResult;
    auto menu_request_pending(Serial request) const -> bool { return popup_ && (*popup_)->request() == request; }
    auto cancel_native_menu(Serial request) -> bool;
    auto has_menu_events() const -> bool { return popup_ && (*popup_)->pending(); }
    void take_menu_events(Vec<DesktopEvent> &out);
    auto roundtrip() -> Result<empty, WaylandWindowError>;
    auto prepare_wait_group(Vec<ffi::pollfd> &fds, Index &timeout) -> bool;
    void cancel_wait_group();
    auto wait_for_events(Index milliseconds, int wake_fd, int runtime_fd, Serial observed_display_revision, bool &redraw)
        -> Result<empty, gpu::Error>;
    auto set_file_drop(bool enabled) -> bool {
        if (enabled && !input().clipboard().supports_file_drop())
            return false;
        input().clipboard().set_file_drop(enabled);
        return true;
    }
    void take_file_drops(Vec<DesktopEvent> &out) { input().clipboard().take_file_drops(out); }
    auto take_input() -> Vec<InputEvent>;
    auto take_dropped_input() -> Serial { return connection_.input().take_dropped_input(); }
    static auto surface_extension() -> const char *;
    static auto create_surface(const vvk::Instance &instance, const WindowOwner<WaylandWindow> &native)
        -> Result<gpu::NativeSurface, gpu::Error>;
    auto request_frame_signal() -> Result<Serial, WaylandWindowError>;
    auto frame_signal(Serial token) const -> Option<bool> {
        if (!token || token != frame_signal_token_)
            return None();
        return Some(bool(frame_signal_ready_));
    }
    auto frame_signal_pending() const -> bool { return frame_signal_ != nullptr; }
    auto cancel_frame_signal(Serial token) -> bool;
    void clear_frame_signal() {
        if (frame_signal_)
            ffi::wl_callback_destroy(frame_signal_);
        frame_signal_ = nullptr;
        frame_signal_token_ = 0;
        frame_signal_ready_ = false;
    }
    auto resize(rstd::uint32_t width, rstd::uint32_t height) -> Result<empty, WaylandWindowError>;
    auto set_fullscreen(bool enabled) -> Result<empty, WaylandWindowError>;
    auto decoration() const -> Option<WindowDecoration>;
    auto uses_client_appearance() const -> bool { return decoration_policy_ != WindowDecoration::System; }
    auto client_transparency() const -> WindowTransparency {
        return appearance_enabled_ ? WindowTransparency::Transparent : WindowTransparency::Opaque;
    }
    auto corners() const -> CornerRadii;
    void configure_presentation(bool transparent);
    void composite_alpha_changed(VkCompositeAlphaFlagBitsKHR alpha);
    auto surface_info() const -> SurfaceInfo;
    auto buffer_extent() const -> VkExtent2D;
    void prepare_frame(SurfaceInfo info);
    auto observes_presentation() -> bool { return connection_.presentation() != nullptr; }
    auto observe_present(FrameIdentity frame) -> bool;
    auto poll_observations() -> Vec<gpu::PresentationSample>;
    void accept_frame(SurfaceInfo info);
    void reject_frame(SurfaceInfo info);
    auto frame_opportunity() const -> Option<Serial>;
    auto set_chrome_regions(slice<WindowChromeRegion> regions, Serial generation) -> Result<empty, WindowActionError>;
    auto maximized() const -> Option<bool> {
        return configured_ && mode_known_ ? Some(bool(maximized_)) : None<bool>();
    }
    auto set_maximized(bool enabled) -> Result<empty, WindowActionError>;
    auto fullscreen() const -> Option<bool> {
        return configured_ && mode_known_ ? Some(bool(fullscreen_)) : None<bool>();
    }
    auto suspended() const -> Option<bool> {
        return toplevel_ && ffi::xdg_toplevel_get_version(toplevel_) >= 6 && configured_ && mode_known_
                   ? Some(bool(suspended_))
                   : None<bool>();
    }
    auto window_capabilities() const -> WindowCapabilities;
    auto minimize() -> bool {
        if (!toplevel_)
            return false;
        ffi::xdg_toplevel_set_minimized(toplevel_);
        return true;
    }
    auto set_minimum_size(rstd::uint32_t width, rstd::uint32_t height) -> Result<empty, WaylandWindowError>;
    void deactivate();
    void close();
    auto display() const -> ffi::wl_display * { return connection_.display(); }
    auto surface() const -> ffi::wl_surface * { return surface_; }
    auto configured() const -> bool { return configured_; }
    auto close_requested() const -> bool { return close_requested_; }
    auto take_close_request() -> bool { return rstd::exchange(close_requested_, false); }
    auto width() const -> rstd::uint32_t { return width_; }
    auto height() const -> rstd::uint32_t { return height_; }
    auto scale() const -> Scalar { return Scalar(scale_numerator_) / 120; }
    auto pixel_width() const -> rstd::uint32_t { return rstd::uint32_t(pixels(width_, scale_numerator_)); }
    auto pixel_height() const -> rstd::uint32_t { return rstd::uint32_t(pixels(height_, scale_numerator_)); }
    auto failed() const -> bool {
        return scale_failed_ || connection_.failed() || frame_pacing_.lock().unwrap()->failed;
    }
    auto displays() const -> DisplaySnapshot { return connection_.outputs().snapshot(); }
    auto display_revision() const -> Serial { return connection_.outputs().revision(); }
    auto minimum_size() const -> Size { return { Scalar(minimum_width_), Scalar(minimum_height_) }; }
    auto revision() const -> rstd::uint64_t { return revision_; }
    auto input() -> WaylandInput & { return connection_.input(); }
};
} // namespace vui::host::detail
