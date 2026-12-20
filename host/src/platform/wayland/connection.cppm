module vui.host:platform.wayland.connection;
import :platform.wayland.ffi;
import :platform.wayland.input;
import :platform.wayland.outputs;
import :platform.wayland.presentation;
import :desktop;
import :window;
import rstd;

namespace vui::host::detail {
using namespace rstd::prelude;
using namespace rstd::literals;

enum class WaylandConnectionError { State,
                                    Library,
                                    Connect,
                                    Registry,
                                    MissingGlobals,
                                    Protocol };

class WaylandConnection {
    Option<rstd::sync::Arc<ffi::WaylandDispatch>> api_;
    ffi::wl_display *display_ {};
    ffi::wl_registry *registry_ {};
    ffi::wl_compositor *compositor_ {};
    rstd::sync::Mutex<empty> subsurface_globals_;
    ffi::wl_shm *shm_ {};
    ffi::wl_subcompositor *subcompositor_ {};
    rstd::uint32_t shm_name_ {}, subcompositor_name_ {};
    ffi::xdg_wm_base *shell_ {};
    Option<rstd::uint32_t> toplevel_icon_name_;
    Option<rstd::uint32_t> foreign_exporter_name_;
    ffi::xdg_activation_v1 *activation_ {};
    rstd::uint32_t activation_name_ {};
    ffi::xdg_activation_token_v1 *activation_token_ {};
    ffi::wl_surface *activation_surface_ {};
    ffi::zxdg_decoration_manager_v1 *decoration_ {};
    rstd::uint32_t decoration_name_ {};
    ffi::wp_fractional_scale_manager_v1 *fractional_ {};
    ffi::wp_viewporter *viewporter_ {};
    rstd::uint32_t fractional_name_ {}, viewporter_name_ {};
    void *scaling_sink_ {};
    void (*scaling_changed_)(void *) {};
    bool listener_failed_ {};
    WaylandInput input_;
    WaylandOutputs outputs_;
    Option<Box<WaylandPresentation>> presentation_;

    static void ping(void *, ffi::xdg_wm_base *shell, rstd::uint32_t serial) { ffi::xdg_wm_base_pong(shell, serial); }
    static void global(void *data, ffi::wl_registry *registry, rstd::uint32_t name, const char *interface,
                       rstd::uint32_t version);
    static void removed(void *data, ffi::wl_registry *, rstd::uint32_t name);
    static void activation_done(void *data, ffi::xdg_activation_token_v1 *request, const char *token);
    ffi::wl_registry_listener registry_listener_ { global, removed };
    ffi::xdg_wm_base_listener shell_listener_ { ping };
    ffi::xdg_activation_token_v1_listener activation_listener_ { activation_done };
    void clear_activation();

    auto fail(WaylandConnectionError error) -> Result<empty, WaylandConnectionError> {
        close();
        return Err(error);
    }

  public:
    WaylandConnection() = default;
    WaylandConnection(const WaylandConnection &) = delete;
    auto operator=(const WaylandConnection &) -> WaylandConnection & = delete;
    ~WaylandConnection() { close(); }

    auto open(const char *name = nullptr, bool presentation_feedback = false) -> Result<empty, WaylandConnectionError>;
    void close();
    auto request_activation(ffi::wl_surface *surface, ref<str> token) -> Result<empty, WindowActionError>;
    auto export_toplevel(ffi::wl_surface *surface) const -> Result<ffi::zxdg_exported_v2 *, DesktopPortalError>;
    void cancel_activation();
    auto display() const -> ffi::wl_display * { return display_; }
    auto compositor() const -> ffi::wl_compositor * { return compositor_; }
    void with_subsurface_globals(auto use) {
        auto guard = subsurface_globals_.lock().unwrap();
        if (subcompositor_ && viewporter_ && shm_)
            use(compositor_, subcompositor_, viewporter_, shm_);
    }
    auto shell() const -> ffi::xdg_wm_base * { return shell_; }
    auto bind_toplevel_icon_manager() const -> ffi::xdg_toplevel_icon_manager_v1 *;
    void with_shm(auto use) {
        auto guard = subsurface_globals_.lock().unwrap();
        if (shm_)
            use(shm_);
    }
    auto decoration() const -> ffi::zxdg_decoration_manager_v1 * { return decoration_; }
    auto input() -> WaylandInput & { return input_; }
    auto outputs() -> WaylandOutputs & { return outputs_; }
    auto outputs() const -> const WaylandOutputs & { return outputs_; }
    auto presentation() -> WaylandPresentation * { return presentation_ ? &**presentation_ : nullptr; }
    void set_scaling_callback(void *sink, void (*callback)(void *)) {
        scaling_sink_ = sink;
        scaling_changed_ = callback;
    }
    auto fractional() const -> ffi::wp_fractional_scale_manager_v1 * { return fractional_; }
    auto viewporter() const -> ffi::wp_viewporter * { return viewporter_; }
    auto failed() const -> bool { return listener_failed_ || input_.failed() || outputs_.failed(); }
};
} // namespace vui::host::detail
