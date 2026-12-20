module vui.host;
import :platform.wayland.connection;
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

void WaylandConnection::global(void *data, ffi::wl_registry *registry, rstd::uint32_t name, const char *interface,
                               rstd::uint32_t version) {
    auto &self = *static_cast<WaylandConnection *>(data);
    auto text = rstd::ffi::CStr::from_ptr(interface).to_str();
    if (text.is_err())
        return;
    if (*text == "wl_compositor"_str && !self.compositor_) {
        auto selected = version < 4 ? version : 4;
        self.compositor_ = static_cast<ffi::wl_compositor *>(
            ffi::wl_registry_bind(registry, name, &ffi::wl_compositor_interface, selected));
    }
    if (*text == "xdg_wm_base"_str && !self.shell_) {
        auto selected = version < 6 ? version : 6;
        self.shell_ = static_cast<ffi::xdg_wm_base *>(
            ffi::wl_registry_bind(registry, name, &ffi::xdg_wm_base_interface, selected));
        if (self.shell_ && ffi::xdg_wm_base_add_listener(self.shell_, &self.shell_listener_, &self) != 0)
            self.listener_failed_ = true;
    }
    if (*text == "xdg_activation_v1"_str && !self.activation_) {
        self.activation_ = static_cast<ffi::xdg_activation_v1 *>(
            ffi::wl_registry_bind(registry, name, &ffi::xdg_activation_v1_interface, 1));
        if (self.activation_)
            self.activation_name_ = name;
    }
    if (*text == "xdg_toplevel_icon_manager_v1"_str && version >= 1 && !self.toplevel_icon_name_)
        self.toplevel_icon_name_ = Some(name);
    if (*text == "zxdg_exporter_v2"_str && version >= 1 && !self.foreign_exporter_name_)
        self.foreign_exporter_name_ = Some(name);
    if (*text == "wl_shm"_str && !self.shm_) {
        auto guard = self.subsurface_globals_.lock().unwrap();
        self.shm_ = static_cast<ffi::wl_shm *>(ffi::wl_registry_bind(registry, name, &ffi::wl_shm_interface, 1));
        self.shm_name_ = name;
    }
    if (*text == "wl_subcompositor"_str && !self.subcompositor_) {
        auto guard = self.subsurface_globals_.lock().unwrap();
        self.subcompositor_ = static_cast<ffi::wl_subcompositor *>(
            ffi::wl_registry_bind(registry, name, &ffi::wl_subcompositor_interface, 1));
        self.subcompositor_name_ = name;
    }
    if (*text == "zxdg_decoration_manager_v1"_str && !self.decoration_) {
        self.decoration_ = static_cast<ffi::zxdg_decoration_manager_v1 *>(
            ffi::wl_registry_bind(registry, name, &ffi::zxdg_decoration_manager_v1_interface, 1));
        if (!self.decoration_)
            self.listener_failed_ = true;
        else
            self.decoration_name_ = name;
    }
    if (*text == "wl_seat"_str)
        self.input_.bind(registry, name, version);
    if (*text == "wp_cursor_shape_manager_v1"_str)
        self.input_.bind_cursor(registry, name);
    if (*text == "wl_output"_str)
        self.outputs_.bind(registry, name, version);
    if (*text == "wp_presentation"_str && self.presentation_)
        (*self.presentation_)->bind(registry, name);
    if (*text == "zxdg_output_manager_v1"_str)
        self.outputs_.bind_manager(registry, name, version);
    if (*text == "wp_fractional_scale_manager_v1"_str && !self.fractional_) {
        self.fractional_ = static_cast<ffi::wp_fractional_scale_manager_v1 *>(
            ffi::wl_registry_bind(registry, name, &ffi::wp_fractional_scale_manager_v1_interface, 1));
        if (!self.fractional_)
            self.listener_failed_ = true;
        else {
            self.fractional_name_ = name;
            if (self.scaling_changed_)
                self.scaling_changed_(self.scaling_sink_);
        }
    }
    if (*text == "wp_viewporter"_str && !self.viewporter_) {
        auto guard = self.subsurface_globals_.lock().unwrap();
        self.viewporter_ =
            static_cast<ffi::wp_viewporter *>(ffi::wl_registry_bind(registry, name, &ffi::wp_viewporter_interface, 1));
        if (!self.viewporter_)
            self.listener_failed_ = true;
        else {
            self.viewporter_name_ = name;
            if (self.scaling_changed_)
                self.scaling_changed_(self.scaling_sink_);
        }
    }
    if (*text == "wl_data_device_manager"_str)
        self.input_.bind_clipboard(registry, name, version);
    if (*text == "zwp_text_input_manager_v3"_str)
        self.input_.bind_text(registry, name, version);
}

void WaylandConnection::removed(void *data, ffi::wl_registry *, rstd::uint32_t name) {
    auto &self = *static_cast<WaylandConnection *>(data);
    self.outputs_.remove_manager(name);
    self.outputs_.remove(name);
    if (self.presentation_)
        (*self.presentation_)->remove(name);
    self.input_.remove(name);
    if (self.activation_ && self.activation_name_ == name)
        self.clear_activation();
    if (self.toplevel_icon_name_ == Some(name))
        self.toplevel_icon_name_ = None();
    if (self.foreign_exporter_name_ == Some(name))
        self.foreign_exporter_name_ = None();
    {
        auto guard = self.subsurface_globals_.lock().unwrap();
        if (self.shm_ && self.shm_name_ == name)
            ffi::wl_shm_destroy(rstd::exchange(self.shm_, nullptr));
        if (self.subcompositor_ && self.subcompositor_name_ == name)
            ffi::wl_subcompositor_destroy(rstd::exchange(self.subcompositor_, nullptr));
        if (self.viewporter_ && self.viewporter_name_ == name) {
            ffi::viewporter_destroy(self.viewporter_);
            self.viewporter_ = nullptr;
            self.viewporter_name_ = 0;
        }
    }
    if (self.decoration_ && self.decoration_name_ == name) {
        ffi::destroy_manager(self.decoration_);
        self.decoration_ = nullptr;
        self.decoration_name_ = 0;
    }
    if (self.fractional_ && self.fractional_name_ == name) {
        ffi::fractional_manager_destroy(self.fractional_);
        self.fractional_ = nullptr;
        self.fractional_name_ = 0;
    }
}

auto WaylandConnection::bind_toplevel_icon_manager() const -> ffi::xdg_toplevel_icon_manager_v1 * {
    if (!toplevel_icon_name_)
        return nullptr;
    return static_cast<ffi::xdg_toplevel_icon_manager_v1 *>(
        ffi::wl_registry_bind(registry_, *toplevel_icon_name_, &ffi::xdg_toplevel_icon_manager_v1_interface, 1));
}

auto WaylandConnection::export_toplevel(ffi::wl_surface *surface) const
    -> Result<ffi::zxdg_exported_v2 *, DesktopPortalError> {
    if (!foreign_exporter_name_)
        return Ok(static_cast<ffi::zxdg_exported_v2 *>(nullptr));
    auto exporter = static_cast<ffi::zxdg_exporter_v2 *>(
        ffi::wl_registry_bind(registry_, *foreign_exporter_name_, &ffi::zxdg_exporter_v2_interface, 1));
    if (!exporter)
        return Err(DesktopPortalError::Failed);
    auto exported = ffi::export_toplevel(exporter, surface);
    ffi::destroy_manager(exporter);
    if (!exported)
        return Err(DesktopPortalError::Failed);
    return Ok(rstd::move(exported));
}

auto WaylandConnection::request_activation(ffi::wl_surface *surface, ref<str> token) -> Result<empty, WindowActionError> {
    if (!activation_)
        return Err(WindowActionError::Unsupported);
    auto size = token->len().to_primitive();
    if (size) {
        constexpr auto max_token_bytes = 4096u;
        if (size > max_token_bytes)
            return Err(WindowActionError::Failed);
        const auto *bytes = reinterpret_cast<const char *>(token->as_bytes().as_raw_ptr());
        char native_token[max_token_bytes + 1];
        for (decltype(size) i = 0; i < size; ++i) {
            if (!bytes[i])
                return Err(WindowActionError::Failed);
            native_token[i] = bytes[i];
        }
        native_token[size] = '\0';
        cancel_activation();
        ffi::activate(activation_, native_token, surface);
        return Ok(empty {});
    }
    if (activation_token_)
        return Ok(empty {});
    activation_token_ = ffi::get_activation_token(activation_);
    if (!activation_token_)
        return Err(WindowActionError::Failed);
    if (ffi::add_listener(activation_token_, &activation_listener_, this) != 0) {
        cancel_activation();
        return Err(WindowActionError::Failed);
    }
    activation_surface_ = surface;
    ffi::set_surface(activation_token_, surface);
    ffi::commit(activation_token_);
    return Ok(empty {});
}

void WaylandConnection::activation_done(void *data, ffi::xdg_activation_token_v1 *request, const char *token) {
    auto &self = *static_cast<WaylandConnection *>(data);
    if (request != self.activation_token_)
        return;
    if (token)
        ffi::activate(self.activation_, token, self.activation_surface_);
    self.cancel_activation();
}

void WaylandConnection::cancel_activation() {
    activation_surface_ = nullptr;
    if (activation_token_)
        ffi::destroy(rstd::exchange(activation_token_, nullptr));
}

void WaylandConnection::clear_activation() {
    cancel_activation();
    if (activation_)
        ffi::destroy_manager(rstd::exchange(activation_, nullptr));
    activation_name_ = 0;
}

auto WaylandConnection::open(const char *name, bool presentation_feedback) -> Result<empty, WaylandConnectionError> {
    if (display_)
        return Err(WaylandConnectionError::State);
    listener_failed_ = false;
    auto loaded = ffi::WaylandDispatch::open();
    if (loaded.is_err())
        return Err(WaylandConnectionError::Library);
    api_ = Some(rstd::move(loaded).unwrap());
    if (!input_.load())
        return fail(WaylandConnectionError::Library);
    display_ = ffi::wl_display_connect(name);
    if (!display_)
        return fail(WaylandConnectionError::Connect);
    const auto observe = rstd::env::var("VUI_WAYLAND_PRESENTATION"_str);
    if (observe ? observe->as_str() == "1"_str : presentation_feedback)
        presentation_ = Some(Box<WaylandPresentation>::make());
    registry_ = ffi::wl_display_get_registry(display_);
    if (!registry_ || ffi::wl_registry_add_listener(registry_, &registry_listener_, this) != 0)
        return fail(WaylandConnectionError::Registry);
    if (ffi::wl_display_roundtrip(display_) < 0 || listener_failed_ || input_.failed() || outputs_.failed())
        return fail(WaylandConnectionError::Protocol);
    if (!compositor_ || !shell_)
        return fail(WaylandConnectionError::MissingGlobals);
    if (ffi::wl_display_roundtrip(display_) < 0 || input_.failed() || outputs_.failed())
        return fail(WaylandConnectionError::Protocol);
    return Ok(empty {});
}

void WaylandConnection::close() {
    presentation_ = None();
    input_.close();
    outputs_.close();
    clear_activation();
    if (fractional_)
        ffi::fractional_manager_destroy(fractional_);
    if (viewporter_)
        ffi::viewporter_destroy(viewporter_);
    if (decoration_)
        ffi::destroy_manager(decoration_);
    if (shm_)
        ffi::wl_shm_destroy(rstd::exchange(shm_, nullptr));
    if (subcompositor_)
        ffi::wl_subcompositor_destroy(rstd::exchange(subcompositor_, nullptr));
    if (shell_)
        ffi::xdg_wm_base_destroy(shell_);
    if (compositor_)
        ffi::wl_compositor_destroy(compositor_);
    if (registry_)
        ffi::wl_registry_destroy(registry_);
    if (display_)
        ffi::wl_display_disconnect(display_);
    shell_ = nullptr;
    toplevel_icon_name_ = None();
    foreign_exporter_name_ = None();
    decoration_ = nullptr;
    decoration_name_ = 0;
    fractional_ = nullptr;
    viewporter_ = nullptr;
    fractional_name_ = viewporter_name_ = 0;
    compositor_ = nullptr;
    registry_ = nullptr;
    display_ = nullptr;
    api_ = None();
}
} // namespace vui::host::detail
