module vui.host;
import :platform.wayland.window;
import :platform.window_owner;
import :platform.wayland.connection;
import :platform.wayland.popup;
import :platform.wayland.presentation;
import :platform.wayland.resize_border;
import :platform.wayland.toplevel_icon;
import :platform.linux.poll;
import :platform.linux.chrome;
import :platform.wayland.ffi;
import :platform.linux.ffi;
import :desktop;
import :display;
import :window;
import vui.render;
import vvk;
import rstd;

namespace vui::host::detail {
using namespace rstd::prelude;
using namespace rstd::literals;

static_assert(ChromeTop == unsigned(ffi::XDG_TOPLEVEL_RESIZE_EDGE_TOP) &&
              ChromeBottom == unsigned(ffi::XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM) &&
              ChromeLeft == unsigned(ffi::XDG_TOPLEVEL_RESIZE_EDGE_LEFT) &&
              ChromeRight == unsigned(ffi::XDG_TOPLEVEL_RESIZE_EDGE_RIGHT));

void WaylandWindow::preferred_scale(void *data, ffi::wp_fractional_scale_v1 *, rstd::uint32_t numerator) {
    auto &self = *static_cast<WaylandWindow *>(data);
    if (!self.valid_scale(numerator, self.width_, self.height_)) {
        self.scale_failed_ = true;
        return;
    }
    if (self.scale_numerator_ != numerator) {
        self.scale_numerator_ = numerator;
        self.mark_geometry_changed();
    }
}

void WaylandWindow::setup_fractional() {
    if (!surface_ || fractional_ || !connection_.fractional() || !connection_.viewporter())
        return;
    auto viewport = ffi::viewport_create(connection_.viewporter(), surface_);
    if (!viewport) {
        scale_failed_ = true;
        return;
    }
    auto fractional = ffi::fractional_create(connection_.fractional(), surface_);
    if (!fractional) {
        ffi::viewport_destroy(viewport);
        scale_failed_ = true;
        return;
    }
    if (ffi::fractional_listener(fractional, &fractional_listener_, this)) {
        ffi::fractional_destroy(fractional);
        ffi::viewport_destroy(viewport);
        scale_failed_ = true;
        return;
    }
    {
        auto lock = appearance_ack_.lock().unwrap();
        viewport_ = viewport;
    }
    fractional_ = fractional;
    if (!manages_surface_geometry()) {
        ffi::viewport_destination(viewport_, rstd::int32_t(width_), rstd::int32_t(height_));
        if (ffi::wl_surface_get_version(surface_) >= ffi::WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)
            ffi::wl_surface_set_buffer_scale(surface_, 1);
    }
    mark_geometry_changed();
}

void WaylandWindow::update_scale() {
    if (!surface_)
        return;
    if (viewport_ && !manages_surface_geometry())
        ffi::viewport_destination(viewport_, rstd::int32_t(width_), rstd::int32_t(height_));
    if (fractional_) {
        if (!valid_scale(scale_numerator_, width_, height_))
            scale_failed_ = true;
        return;
    }
    auto scale = ffi::wl_surface_get_version(surface_) >= ffi::WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION
                     ? connection_.outputs().scale()
                     : 1;
    auto numerator = rstd::uint64_t(scale) * 120;
    if (numerator > ~rstd::uint32_t {} || !valid_scale(rstd::uint32_t(numerator), width_, height_)) {
        scale_failed_ = true;
        return;
    }
    if (scale_numerator_ == numerator)
        return;
    scale_numerator_ = rstd::uint32_t(numerator);
    if (!manages_surface_geometry())
        ffi::wl_surface_set_buffer_scale(surface_, scale);
    mark_geometry_changed();
}

void WaylandWindow::frame_done(void *data, ffi::wl_callback *callback, rstd::uint32_t) {
    auto &self = *static_cast<WaylandWindow *>(data);
    ffi::wl_callback_destroy(callback);
    self.frame_signal_ = nullptr;
    self.frame_signal_ready_ = true;
}

void WaylandWindow::clear_paced_frame(FramePacing &pacing) {
    if (pacing.callback)
        ffi::wl_callback_destroy(rstd::exchange(pacing.callback, nullptr));
    pacing.opportunity = 0;
    pacing.rejected = false;
}

void WaylandWindow::reset_frame_pacing() {
    auto pacing = frame_pacing_.lock().unwrap();
    clear_paced_frame(*pacing);
    *pacing = {};
}

void WaylandWindow::paced_frame_done(void *data, ffi::wl_callback *callback, rstd::uint32_t) {
    auto &self = *static_cast<WaylandWindow *>(data);
    auto pacing = self.frame_pacing_.lock().unwrap();
    if (pacing->callback == callback) {
        clear_paced_frame(*pacing);
        pacing->opportunity = new_session();
    }
}

auto WaylandWindow::frame_opportunity() const -> Option<Serial> {
    auto pacing = frame_pacing_.lock().unwrap();
    // Configure changes the revision even when suspension changes without a size change.
    const Serial generation = configured_ && !suspended_ ? revision_ + 1 : 0;
    if (pacing->generation != generation || pacing->rejected) {
        if (pacing->generation != generation)
            pacing->failed = false;
        clear_paced_frame(*pacing);
        pacing->generation = generation;
        if (generation)
            pacing->opportunity = new_session();
    }
    return pacing->failed ? None<Serial>() : Some(Serial(pacing->opportunity));
}

void WaylandWindow::resize_frame_done(void *data, ffi::wl_callback *, rstd::uint32_t) {
    static_cast<WaylandWindow *>(data)->clear_resize_frame();
}

void WaylandWindow::clear_resize_frame() {
    if (resize_frame_)
        ffi::wl_callback_destroy(rstd::exchange(resize_frame_, nullptr));
}

void WaylandWindow::request_resize_frame() {
    resize_frame_ = ffi::wl_surface_frame(surface_);
    if (resize_frame_ && ffi::wl_callback_add_listener(resize_frame_, &resize_frame_listener_, this))
        clear_resize_frame();
}

void WaylandWindow::configure(void *data, ffi::xdg_surface *, rstd::uint32_t serial) {
    auto &self = *static_cast<WaylandWindow *>(data);
    self.pending_ = Some(Configuration { serial, self.incoming_ });
}

void WaylandWindow::apply_configure(bool pace) {
    if (pending_.is_none())
        return;
    const auto &next = pending_->state;
    const bool mode_changed = mode_known_ != next.mode_known ||
                              (next.mode_known && (fullscreen_ != next.fullscreen || suspended_ != next.suspended ||
                                                   maximized_ != next.maximized || tiled_ != next.tiled));
    const bool interactive = pace && configured_ && next.resizing && !next.suspended && !mode_changed;
    if (interactive && resize_frame_)
        return;
    if (!interactive)
        clear_resize_frame();

    if (!manages_surface_geometry())
        ffi::xdg_surface_ack_configure(xdg_, pending_->serial);
    const bool size_changed = width_ != next.width || height_ != next.height;
    apply_geometry(next);
    if (manages_surface_geometry()) {
        auto ack = appearance_ack_.lock().unwrap();
        // A mapped resize border can retain pointer focus after the compositor's resize grab ends.
        const auto edges = next.resizing ? 0u : allowed_resize_edges();
        *ack = Some(ConfigureAck { revision_ + 1, pending_->serial, edges });
        configure_redraw_ = true;
    }
    pending_ = None();
    connection_.input().update_pointer_cursor();
    if (interactive && size_changed)
        request_resize_frame();
}

void WaylandWindow::apply_geometry(const Configure &next) {
    const bool size_changed = width_ != next.width || height_ != next.height;
    const bool mode_changed = mode_known_ != next.mode_known ||
                              (next.mode_known && (fullscreen_ != next.fullscreen || suspended_ != next.suspended ||
                                                   maximized_ != next.maximized || tiled_ != next.tiled));
    const bool changed = !configured_ || size_changed || mode_changed || decoration_mode_ != next.decoration_mode ||
                         activated_ != next.activated || minimize_capability_ != next.minimize_capability ||
                         maximize_capability_ != next.maximize_capability || menu_capability_ != next.menu_capability;
    decoration_mode_ = next.decoration_mode;
    activated_ = next.activated;
    if (next.mode_known && !(fullscreen_ || maximized_) && (next.fullscreen || next.maximized)) {
        windowed_width_ = width_;
        windowed_height_ = height_;
    }
    if (next.mode_known) {
        fullscreen_ = next.fullscreen;
        suspended_ = next.suspended;
        maximized_ = next.maximized;
        tiled_ = next.tiled;
    }
    mode_known_ = next.mode_known;
    minimize_capability_ = next.minimize_capability;
    maximize_capability_ = next.maximize_capability;
    menu_capability_ = next.menu_capability;
    width_ = next.width;
    height_ = next.height;
    auto revision = revision_;
    if (size_changed || !configured_)
        update_scale();
    configured_ = true;
    if (changed && revision_ == revision)
        mark_geometry_changed();
}

void WaylandWindow::resize(void *data, ffi::xdg_toplevel *, rstd::int32_t width, rstd::int32_t height,
                           ffi::wl_array *states) {
    auto &self = *static_cast<WaylandWindow *>(data);
    auto &next = self.incoming_;
    next.mode_known = !states || (states->size % sizeof(rstd::uint32_t) == 0 && (!states->size || states->data));
    next.fullscreen = !next.mode_known && self.fullscreen_;
    next.suspended = !next.mode_known && self.suspended_;
    next.maximized = !next.mode_known && self.maximized_;
    next.tiled = next.mode_known ? 0 : self.tiled_;
    next.resizing = false;
    if (next.mode_known)
        next.activated = false;
    if (next.mode_known && states && states->data) {
        auto values = static_cast<const rstd::uint32_t *>(states->data);
        for (rstd::usize i {}; i < rstd::usize(states->size / sizeof(rstd::uint32_t)); i += rstd::usize(1)) {
            auto value = values[i.to_primitive()];
            next.fullscreen |= value == ffi::XDG_TOPLEVEL_STATE_FULLSCREEN;
            next.suspended |= value == ffi::XDG_TOPLEVEL_STATE_SUSPENDED;
            next.resizing |= value == ffi::XDG_TOPLEVEL_STATE_RESIZING;
            next.maximized |= value == ffi::XDG_TOPLEVEL_STATE_MAXIMIZED;
            next.activated |= value == ffi::XDG_TOPLEVEL_STATE_ACTIVATED;
            if (value == ffi::XDG_TOPLEVEL_STATE_TILED_LEFT)
                next.tiled |= ffi::XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
            else if (value == ffi::XDG_TOPLEVEL_STATE_TILED_RIGHT)
                next.tiled |= ffi::XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
            else if (value == ffi::XDG_TOPLEVEL_STATE_TILED_TOP)
                next.tiled |= ffi::XDG_TOPLEVEL_RESIZE_EDGE_TOP;
            else if (value == ffi::XDG_TOPLEVEL_STATE_TILED_BOTTOM)
                next.tiled |= ffi::XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
        }
    }
    const bool applied_expanded = self.fullscreen_ || self.maximized_;
    const auto *pending = self.pending_ ? &self.pending_->state : nullptr;
    const bool previous_expanded = pending ? pending->fullscreen || pending->maximized : applied_expanded;
    auto previous_width = pending ? pending->width : self.width_;
    auto previous_height = pending ? pending->height : self.height_;
    if (previous_expanded && !(next.fullscreen || next.maximized)) {
        previous_width = applied_expanded ? self.windowed_width_ : self.width_;
        previous_height = applied_expanded ? self.windowed_height_ : self.height_;
    }
    next.width = width > 0 ? rstd::uint32_t(width) : previous_width;
    next.height = height > 0 ? rstd::uint32_t(height) : previous_height;
}

void WaylandWindow::capabilities(void *data, ffi::xdg_toplevel *, ffi::wl_array *values) {
    auto &self = *static_cast<WaylandWindow *>(data);
    if (!values || values->size % sizeof(rstd::uint32_t) || (values->size && !values->data)) {
        self.incoming_.minimize_capability = None();
        self.incoming_.maximize_capability = None();
        self.incoming_.menu_capability = None();
        return;
    }
    bool minimize {}, maximize {}, menu {};
    auto items = static_cast<const rstd::uint32_t *>(values->data);
    for (rstd::usize i {}; i < rstd::usize(values->size / sizeof(rstd::uint32_t)); i += rstd::usize(1)) {
        auto capability = items[i.to_primitive()];
        minimize |= capability == ffi::XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE;
        maximize |= capability == ffi::XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE;
        menu |= capability == ffi::XDG_TOPLEVEL_WM_CAPABILITIES_WINDOW_MENU;
    }
    self.incoming_.minimize_capability = Some(minimize);
    self.incoming_.maximize_capability = Some(maximize);
    self.incoming_.menu_capability = Some(menu);
}

auto WaylandWindow::open(const char *title, rstd::uint32_t width, rstd::uint32_t height, const char *display,
                         WindowDecoration decoration, ClientShadow shadow, Scalar client_corner_radius,
                         const char *app_id, WindowIcon icon, bool presentation_feedback)
    -> Result<empty, WaylandWindowError> {
    if (surface_)
        return Err(WaylandWindowError::State);
    if (!title || !width || !height || width > 32768 || height > 32768 ||
        !valid_client_corner_radius(client_corner_radius))
        return Err(WaylandWindowError::InvalidSize);
    connection_.outputs().set_callback(this, [](void *data) {
        static_cast<WaylandWindow *>(data)->update_scale();
    });
    connection_.set_scaling_callback(this, [](void *data) {
        static_cast<WaylandWindow *>(data)->setup_fractional();
    });
    auto connected = connection_.open(display, presentation_feedback);
    if (connected.is_err())
        return Err(WaylandWindowError::Connection);
    width_ = incoming_.width = width;
    height_ = incoming_.height = height;
    decoration_policy_ = decoration;
    shadow_style_ = shadow;
    client_corner_radius_ = client_corner_radius;
    windowed_width_ = width;
    windowed_height_ = height;
    minimum_width_ = minimum_height_ = 0;
    scale_numerator_ = 120;
    scale_failed_ = false;
    revision_ = 0;
    configured_ = close_requested_ = fullscreen_ = mode_known_ = suspended_ = false;
    minimize_capability_ = None();
    surface_ = ffi::wl_compositor_create_surface(connection_.compositor());
    if (!surface_)
        return fail(WaylandWindowError::Surface);
    if (ffi::wl_surface_add_listener(surface_, &surface_output_listener_, this) != 0)
        return fail(WaylandWindowError::Listener);
    setup_fractional();
    if (scale_failed_)
        return fail(WaylandWindowError::Protocol);
    connection_.input().set_surface(surface_);
    connection_.input().set_generation(revision_ + 1);
    xdg_ = ffi::xdg_wm_base_get_xdg_surface(connection_.shell(), surface_);
    if (!xdg_)
        return fail(WaylandWindowError::Surface);
    if (ffi::xdg_surface_add_listener(xdg_, &surface_listener_, this) != 0)
        return fail(WaylandWindowError::Listener);
    toplevel_ = ffi::xdg_surface_get_toplevel(xdg_);
    if (!toplevel_)
        return fail(WaylandWindowError::Surface);
    if (ffi::xdg_toplevel_add_listener(toplevel_, &toplevel_listener_, this) != 0)
        return fail(WaylandWindowError::Listener);
    ffi::xdg_toplevel_set_title(toplevel_, title);
    if (app_id)
        ffi::xdg_toplevel_set_app_id(toplevel_, app_id);
    if (auto manager = decoration == WindowDecoration::System ? connection_.decoration() : nullptr) {
        decoration_ = ffi::create(manager, toplevel_);
        if (!decoration_)
            return fail(WaylandWindowError::Surface);
        if (ffi::listen(decoration_, &decoration_listener_, this))
            return fail(WaylandWindowError::Listener);
        ffi::server_side(decoration_);
    }
    if (decoration != WindowDecoration::System) {
        connection_.input().set_chrome_handler(
            this,
            [](void *data, ffi::wl_seat *seat, ffi::wl_surface *surface, ChromeInput type, Point position, const WaylandInputGeometry *geometry, PointerButton button, rstd::uint32_t serial, rstd::uint32_t time) {
                return static_cast<WaylandWindow *>(data)->chrome_input(seat, surface, type, position, geometry, button, serial, time);
            },
            [](void *data, ffi::wl_surface *surface) {
                return static_cast<WaylandWindow *>(data)->resize_border_.lock().unwrap()->edges(surface) != 0;
            },
            [](void *data, ffi::wl_surface *surface, Point position, const WaylandInputGeometry *geometry) {
                return static_cast<WaylandWindow *>(data)->resize_edges(surface, position, geometry);
            },
            [](void *data) {
                return static_cast<WaylandWindow *>(data)->content_geometry();
            });
    }
    set_icon(icon);
    ffi::wl_surface_commit(surface_);
    return Ok(empty {});
}

void WaylandWindow::set_icon(WindowIcon icon, const gpu::Renderer *renderer) {
    set_toplevel_icon(connection_, toplevel_, icon, renderer);
}

auto WaylandWindow::request_activation(ref<str> token) -> Result<empty, WindowActionError> {
    if (!surface_)
        return Err(WindowActionError::Unavailable);
    return connection_.request_activation(surface_, token);
}

void WaylandWindow::portal_handle(void *data, ffi::zxdg_exported_v2 *exported, const char *handle) {
    auto &self = *static_cast<WaylandWindow *>(data);
    if (exported != self.portal_export_)
        return;
    auto text = rstd::ffi::CStr::from_ptr(handle ? handle : "").to_str();
    if (text.is_err() || (*text).is_empty()) {
        self.clear_portal_parent();
        self.portal_export_failed_ = true;
        return;
    }
    auto parent = String::make("wayland:"_str);
    parent.push_str(*text);
    self.portal_handle_ = Some(rstd::move(parent));
}

auto WaylandWindow::portal_parent() -> Result<Option<String>, DesktopPortalError> {
    if (!toplevel_ || close_requested_)
        return Err(DesktopPortalError::Unavailable);
    if (portal_export_failed_)
        return Err(DesktopPortalError::Failed);
    if (portal_handle_)
        return Ok(Some(portal_handle_->clone()));
    if (portal_export_)
        return Ok(None<String>());
    auto exported = connection_.export_toplevel(surface_);
    if (exported.is_err())
        return Err(exported.unwrap_err());
    if (!*exported)
        return Ok(Some(String::make()));
    portal_export_ = *exported;
    if (ffi::add_listener(portal_export_, &portal_handle_listener_, this) != 0) {
        clear_portal_parent();
        return Err(DesktopPortalError::Failed);
    }
    return Ok(None<String>());
}

auto WaylandWindow::show_native_menu(Serial request, Point position, const NativeMenu &menu) -> DesktopResult {
    if (!configured_ || !xdg_ || suspended_ || close_requested_)
        return Err(DesktopPortalError::Unavailable);
    if (popup_)
        return Err(DesktopPortalError::Busy);
    auto &devices = input();
    auto grab = devices.popup_grab();
    if (!devices.seat() || (!grab && !devices.keyboard_focused()))
        return Err(DesktopPortalError::Unsupported);

    // Window geometry excludes the client shadow.
    const auto geometry = content_geometry();
    auto anchor = [](Scalar value, Scalar extent) {
        if (value <= 0 || extent <= 1)
            return 0;
        return rstd::int32_t(value >= extent ? extent - 1 : value);
    };
    const auto x = anchor(position.x, geometry ? geometry->bounds.width : width_);
    const auto y = anchor(position.y, geometry ? geometry->bounds.height : height_);
    const Index scale = rstd::min(Index(4), 1 + (scale_numerator_ - 1) / 120);
    auto popup = Box<WaylandPopup>::make();
    if (auto opened = popup->open(connection_, xdg_, devices.seat(), grab, x, y, scale, request, menu); !opened)
        return opened;
    devices.set_popup(&*popup);
    popup_ = Some(rstd::move(popup));
    return Ok(empty {});
}

auto WaylandWindow::cancel_native_menu(Serial request) -> bool {
    if (!menu_request_pending(request) || (*popup_)->done())
        return false;
    (*popup_)->cancel();
    return true;
}

void WaylandWindow::clear_popup() {
    if (!popup_)
        return;
    input().set_popup(nullptr);
    popup_ = None();
}

void WaylandWindow::take_menu_events(Vec<DesktopEvent> &out) {
    if (!popup_)
        return;
    (*popup_)->present();
    if ((*popup_)->done()) {
        const bool grabbed = (*popup_)->grabbed();
        out.push((*popup_)->take_result());
        clear_popup();
        if (grabbed)
            input().check_popup_focus(display());
    }
}

void WaylandWindow::clear_portal_parent() {
    if (portal_export_)
        ffi::destroy(rstd::exchange(portal_export_, nullptr));
    portal_handle_ = None();
    portal_export_failed_ = false;
}

auto WaylandWindow::decoration() const -> Option<WindowDecoration> {
    if (!surface_ || !configured_)
        return None();
    if (decoration_policy_ != WindowDecoration::System)
        return Some(WindowDecoration(decoration_policy_));
    if (decoration_mode_ == ffi::ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE)
        return Some(WindowDecoration::System);
    if (!decoration_ || decoration_mode_ == ffi::ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE)
        return Some(WindowDecoration::Client);
    return None();
}

auto WaylandWindow::corners() const -> CornerRadii {
    if (!appearance_enabled_ || !floating())
        return {};
    const auto scale = Scalar(scale_numerator_) / 120;
    const auto radius = rstd::cmp::min(rstd::f64(client_corner_radius_ * scale).round().to_primitive() / scale,
                                       Scalar(rstd::cmp::min(width_, height_)) / 2);
    return { radius, radius, radius, radius };
}

void WaylandWindow::configure_presentation(bool transparent) {
    auto borders = resize_border_.lock().unwrap();
    if (!transparent && !borders->available())
        borders->open(connection_, surface_);
    if (appearance_enabled_ != transparent) {
        appearance_enabled_ = transparent;
        mark_geometry_changed();
    }
}

void WaylandWindow::composite_alpha_changed(VkCompositeAlphaFlagBitsKHR alpha) {
    *pending_transparency_.lock().unwrap() = Some(alpha == VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR);
}

auto WaylandWindow::surface_info() const -> SurfaceInfo {
    SurfaceInfo info { { Scalar(width_), Scalar(height_) }, scale(), revision_ + 1, Some(PixelSize { pixel_width(), pixel_height() }), corners() };
    if (appearance_enabled_ && configured()) {
        const auto edges = allowed_resize_edges();
        auto insets = resize_insets(edges);
        Option<SurfaceShadow> shadow;
        if (edges == all_resize_edges && shadow_style_ != ClientShadow::None) {
            shadow = Some(client_shadow(shadow_style_, activated_));
            // Keep the active extent when focus changes, as in GTK's backdrop style.
            const auto extent = active_client_shadow.insets();
            using rstd::cmp::max;
            insets = { max(insets.left, extent.left), max(insets.top, extent.top), max(insets.right, extent.right), max(insets.bottom, extent.bottom) };
        }
        const auto scaled = [&](Scalar position) {
            return Index(pixels(rstd::uint32_t(position), scale_numerator_));
        };
        const auto x = scaled(insets.left), y = scaled(insets.top);
        info.pixel_size = Some(PixelSize { scaled(insets.left + width_) - x, scaled(insets.top + height_) - y });
        info.presentation = Some(SurfacePresentation {
            { scaled(insets.left + width_ + insets.right), scaled(insets.top + height_ + insets.bottom) },
            x,
            y,
            insets,
            shadow });
    }
    return info;
}

auto WaylandWindow::buffer_extent() const -> VkExtent2D {
    const auto info = surface_info();
    const auto pixels = info.presentation ? info.presentation->extent : *info.pixel_size;
    return { pixels.width, pixels.height };
}

auto WaylandWindow::content_geometry() const -> Option<WaylandInputGeometry> {
    return *committed_geometry_.lock().unwrap();
}

void WaylandWindow::prepare_frame(SurfaceInfo info) {
    if (manages_surface_geometry())
        prepare_appearance(info);
    auto pacing = frame_pacing_.lock().unwrap();
    if (!pacing->generation || pacing->generation != info.generation || pacing->callback || pacing->failed)
        return;
    pacing->opportunity = 0;
    pacing->callback = ffi::wl_surface_frame(surface_);
    if (!pacing->callback || ffi::wl_callback_add_listener(pacing->callback, &paced_frame_listener_, this)) {
        clear_paced_frame(*pacing);
        pacing->failed = true;
    }
}

auto WaylandWindow::observe_present(FrameIdentity frame) -> bool {
    auto pacing = frame_pacing_.lock().unwrap();
    if (pacing->generation && pacing->generation != frame.surface_generation)
        return false;
    return connection_.presentation()->request(surface_, frame);
}

auto WaylandWindow::poll_observations() -> Vec<gpu::PresentationSample> {
    return connection_.presentation()->poll();
}

void WaylandWindow::accept_frame(SurfaceInfo info) {
    if (auto feedback = connection_.presentation())
        feedback->finish(true);
    auto geometry = committed_geometry_.lock().unwrap();
    if (info.presentation) {
        const auto insets = info.presentation->insets;
        *geometry = Some(WaylandInputGeometry { { insets.left, insets.top, info.logical_size.width, info.logical_size.height },
                                                prepared_appearance_.resize_edges,
                                                info.generation });
    } else {
        *geometry = None();
    }
}

void WaylandWindow::reject_frame(SurfaceInfo info) {
    auto pacing = frame_pacing_.lock().unwrap();
    if (auto feedback = connection_.presentation())
        feedback->finish(false);
    if (pacing->generation && pacing->generation == info.generation && pacing->callback)
        pacing->rejected = true;
}

void WaylandWindow::prepare_appearance(SurfaceInfo info) {
    ffi::wp_viewport *viewport;
    {
        auto ack = appearance_ack_.lock().unwrap();
        viewport = viewport_;
        if (*ack && info.generation >= (*ack)->generation) {
            // A queued frame from the previous swapchain must not consume this configure.
            ffi::xdg_surface_ack_configure(xdg_, (*ack)->serial);
            presented_resize_edges_ = (*ack)->resize_edges;
            *ack = None();
        }
    }
    const auto margins = info.presentation ? Some(info.presentation->insets) : None<Insets>();
    const auto insets = margins ? *margins : Insets {};
    const auto edges = (insets.left > 0 ? unsigned(ChromeLeft) : 0u) |
                       (insets.top > 0 ? unsigned(ChromeTop) : 0u) |
                       (insets.right > 0 ? unsigned(ChromeRight) : 0u) |
                       (insets.bottom > 0 ? unsigned(ChromeBottom) : 0u);
    const auto width = rstd::int32_t(info.logical_size.width);
    const auto height = rstd::int32_t(info.logical_size.height);
    const auto x = rstd::int32_t(insets.left), y = rstd::int32_t(insets.top);
    const auto radius = info.corners.top_left;
    resize_border_.lock().unwrap()->prepare(info.logical_size, margins ? 0u : presented_resize_edges_);

    const Appearance next { width, height, radius, margins, viewport, info.scale, edges };
    if (next == prepared_appearance_)
        return;
    if (ffi::wl_surface_get_version(surface_) >= ffi::WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION &&
        (next.scale != prepared_appearance_.scale || next.viewport != prepared_appearance_.viewport))
        ffi::wl_surface_set_buffer_scale(surface_, viewport ? 1 : rstd::int32_t(info.scale));
    prepared_appearance_ = next;
    if (viewport)
        ffi::viewport_destination(viewport, width + x + rstd::int32_t(insets.right), height + y + rstd::int32_t(insets.bottom));
    ffi::xdg_surface_geometry(xdg_, x, y, width, height);
    if (radius == 0 && !margins) {
        ffi::wl_surface_input_region(surface_, nullptr);
    } else if (auto region = ffi::wl_region_create(connection_.compositor())) {
        const auto rows = int(rstd::f64(radius - .5).ceil().to_primitive());
        if (height > 2 * rows)
            ffi::wl_region_add(region, x, y + rows, width, height - 2 * rows);
        for (int row = 0; row < rows; ++row) {
            const auto dy = radius - row - .5;
            const auto inset = int(radius - rstd::f64(radius * radius - dy * dy).sqrt().to_primitive() + .5);
            if (width > 2 * inset) {
                ffi::wl_region_add(region, x + inset, y + row, width - 2 * inset, 1);
                ffi::wl_region_add(region, x + inset, y + height - 1 - row, width - 2 * inset, 1);
            }
        }
        if (margins)
            for (const auto edge : resize_regions) {
                const auto bounds = resize_region_bounds(edge, info.logical_size, edges);
                if (bounds.width > 0 && bounds.height > 0)
                    ffi::wl_region_add(region, x + rstd::int32_t(bounds.x), y + rstd::int32_t(bounds.y), rstd::int32_t(bounds.width), rstd::int32_t(bounds.height));
            }
        ffi::wl_surface_input_region(surface_, region);
        ffi::wl_region_destroy(region);
    }
}

auto WaylandWindow::set_chrome_regions(slice<WindowChromeRegion> regions, Serial generation)
    -> Result<empty, WindowActionError> {
    if (!surface_)
        return Err(WindowActionError::Unavailable);
    if (decoration_policy_ == WindowDecoration::System)
        return Err(WindowActionError::Unsupported);
    if (!generation || generation > revision_ + 1 || !valid_window_chrome_regions(regions))
        return Err(WindowActionError::Failed);
    if (generation == revision_ + 1) {
        chrome_regions_ = Vec<WindowChromeRegion>::from(regions);
        chrome_generation_ = generation;
        if (regions.is_empty())
            caption_.cancel();
    }
    return Ok(empty {});
}

auto WaylandWindow::resize_edges(ffi::wl_surface *surface, Point position,
                                 const WaylandInputGeometry *geometry) const -> unsigned {
    const auto enabled = allowed_resize_edges();
    if (geometry) {
        const auto bounds = geometry->bounds;
        return resize_edges_at(position, { bounds.width, bounds.height }, geometry->resize_edges & enabled);
    }
    const Size size { Scalar(width_), Scalar(height_) };
    const auto borders = resize_border_.lock().unwrap();
    // The compositor can keep the pointer on the content surface after a fallback border resize.
    if (surface == surface_)
        return borders->available() ? resize_edges_at(position, size, enabled) : 0u;
    return resize_region_edges(borders->edges(surface), position, size, enabled);
}

auto WaylandWindow::chrome_input(ffi::wl_seat *seat, ffi::wl_surface *surface, ChromeInput type, Point position,
                                 const WaylandInputGeometry *geometry, PointerButton button, rstd::uint32_t serial,
                                 rstd::uint32_t time) -> bool {
    if (type == ChromeInput::Cancel || !toplevel_ || !seat || !configured_ || fullscreen_ || suspended_) {
        caption_.cancel();
        return false;
    }
    if (pending_ && (pending_->state.width != width_ || pending_->state.height != height_ ||
                     pending_->state.fullscreen != fullscreen_ || pending_->state.maximized != maximized_ ||
                     pending_->state.tiled != tiled_)) {
        caption_.cancel();
        return false;
    }

    const bool have_regions = surface == surface_ && chrome_generation_ == revision_ + 1 &&
                              (!geometry || geometry->generation == chrome_generation_);
    const bool over_caption = have_regions && Rect { 0, 0, Scalar(width_), Scalar(height_) }.contains(position) &&
                              window_chrome_role_at(chrome_regions_.as_slice(), position) == WindowChromeRole::Drag;
    if (type == ChromeInput::Move) {
        if (!caption_.pending())
            return false;
        if (!have_regions || chrome_regions_.is_empty()) {
            caption_.cancel();
        } else if (caption_.drag(position)) {
            // The serial belongs to the press and is valid while its implicit grab is held.
            ffi::xdg_toplevel_move(toplevel_, seat, caption_serial_);
        }
        return true;
    }
    if (type == ChromeInput::Release) {
        if (button == PointerButton::Primary && caption_.release(position, time, over_caption)) {
            if (auto value = maximized())
                (void)set_maximized(!*value);
        }
        return false;
    }

    if (type == ChromeInput::Press && button == PointerButton::Primary && over_caption) {
        caption_serial_ = serial;
        caption_.press(position);
        return true;
    }
    caption_.cancel();

    if (button == PointerButton::Primary) {
        if (auto edges = resize_edges(surface, position, geometry)) {
            ffi::xdg_toplevel_resize(toplevel_, seat, serial, edges);
            return true;
        }
    }
    if (surface != surface_)
        return false;
    if (button == PointerButton::Secondary && over_caption &&
        (ffi::xdg_toplevel_get_version(toplevel_) < 5 || menu_capability_ == Some(true))) {
        const auto content = geometry ? geometry->bounds : Rect {};
        ffi::xdg_toplevel_show_window_menu(toplevel_, seat, serial, rstd::int32_t(position.x + content.x), rstd::int32_t(position.y + content.y));
        return true;
    }
    if (type == ChromeInput::TouchPress && over_caption) {
        ffi::xdg_toplevel_move(toplevel_, seat, serial);
        return true;
    }
    return false;
}

auto WaylandWindow::roundtrip() -> Result<empty, WaylandWindowError> {
    if (!surface_)
        return Err(WaylandWindowError::State);
    if (ffi::wl_display_roundtrip(connection_.display()) < 0)
        return Err(WaylandWindowError::Protocol);
    apply_configure();
    if (failed())
        return Err(WaylandWindowError::Protocol);
    return Ok(empty {});
}

auto WaylandWindow::wait_for_events(Index milliseconds, int wake_fd, int runtime_fd, Serial observed_display_revision, bool &redraw)
    -> Result<empty, gpu::Error> {
    auto native_display = display();
    auto &input = connection_.input();
    if (auto transparent = pending_transparency_.lock().unwrap()->take())
        configure_presentation(*transparent);
    input.update_content_geometry();
    bool dispatched_events {};
    while (ffi::wl_display_prepare_read(native_display) != 0) {
        auto dispatched = ffi::wl_display_dispatch_pending(native_display);
        if (dispatched < 0)
            return Err(gpu::Error { gpu::Stage::Surface });
        dispatched_events |= dispatched > 0;
    }
    input.pump_repeat();
    input.clipboard().drain();
    redraw = redraw || close_requested_ || input.has_input() || display_revision() != observed_display_revision;
    auto timeout = input.clipboard().wait(input.repeat_wait(milliseconds));
    ffi::pollfd descriptors[] { { ffi::wl_display_get_fd(native_display), ffi::POLLIN, 0 },
                                { wake_fd, ffi::POLLIN, 0 },
                                { runtime_fd, ffi::POLLIN, 0 } };
    if (ffi::wl_display_flush(native_display) < 0) {
        if (ffi::error_number() != ffi::EAGAIN) {
            ffi::wl_display_cancel_read(native_display);
            return Err(gpu::Error { gpu::Stage::Surface });
        }
        descriptors[0].events |= ffi::POLLOUT;
    }
    auto fds = mut_ref<ffi::pollfd[]>::from_raw_parts(descriptors, usize(3));
    if (!poll_window(fds, timeout, redraw || dispatched_events || has_menu_events())) {
        ffi::wl_display_cancel_read(native_display);
        return Err(gpu::Error { gpu::Stage::Surface });
    }
    if (descriptors[0].revents & ffi::POLLIN) {
        if (ffi::wl_display_read_events(native_display) < 0)
            return Err(gpu::Error { gpu::Stage::Surface });
        auto dispatched = ffi::wl_display_dispatch_pending(native_display);
        if (dispatched < 0)
            return Err(gpu::Error { gpu::Stage::Surface });
    } else {
        ffi::wl_display_cancel_read(native_display);
    }
    apply_configure();
    input.update_content_geometry();
    input.clipboard().drain();
    redraw |= rstd::exchange(configure_redraw_, false);
    redraw = redraw || close_requested_ || input.has_input() || display_revision() != observed_display_revision;
    return Ok(empty {});
}

auto WaylandWindow::take_input() -> Vec<InputEvent> {
    auto &input = connection_.input();
    input.pump_repeat();
    return input.take_input();
}

auto WaylandWindow::surface_extension() -> const char * { return VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME; }

auto WaylandWindow::create_surface(const vvk::Instance &instance, const WindowOwner<WaylandWindow> &native)
    -> Result<gpu::NativeSurface, gpu::Error> {
    if (!instance)
        return Err(gpu::Error { gpu::Stage::State });
    auto create = instance.Dispatch().vkCreateWaylandSurfaceKHR;
    if (!create)
        return Err(gpu::Error { gpu::Stage::Surface });
    VkWaylandSurfaceCreateInfoKHR info {};
    info.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
    info.display = native->display();
    info.surface = native->surface();
    VkSurfaceKHR surface {};
    auto result = create(*instance, &info, nullptr, &surface);
    if (result != VK_SUCCESS)
        return Err(gpu::Error { gpu::Stage::Surface, result });
    return Ok(gpu::NativeSurface { surface, native.lease() });
}

auto WaylandWindow::request_frame_signal() -> Result<Serial, WaylandWindowError> {
    if (!surface_ || frame_signal_)
        return Err(WaylandWindowError::State);
    auto callback = ffi::wl_surface_frame(surface_);
    if (!callback)
        return Err(WaylandWindowError::Protocol);
    if (ffi::wl_callback_add_listener(callback, &frame_listener_, this)) {
        ffi::wl_callback_destroy(callback);
        return Err(WaylandWindowError::Listener);
    }
    frame_signal_ = callback;
    frame_signal_token_ = new_session();
    frame_signal_ready_ = false;
    return Ok(Serial(frame_signal_token_));
}

auto WaylandWindow::cancel_frame_signal(Serial token) -> bool {
    if (!token || token != frame_signal_token_)
        return false;
    clear_frame_signal();
    return true;
}

auto WaylandWindow::resize(rstd::uint32_t width, rstd::uint32_t height) -> Result<empty, WaylandWindowError> {
    if (!surface_)
        return Err(WaylandWindowError::State);
    if (!width || !height || width > 32768 || height > 32768 || !valid_scale(scale_numerator_, width, height))
        return Err(WaylandWindowError::InvalidSize);
    apply_configure(false);
    if (fullscreen_ || maximized_)
        return Err(WaylandWindowError::State);
    clear_resize_frame();
    if (width_ != width || height_ != height) {
        width_ = incoming_.width = width;
        height_ = incoming_.height = height;
        update_scale();
        mark_geometry_changed();
        connection_.input().update_pointer_cursor();
    }
    return Ok(empty {});
}

auto WaylandWindow::set_fullscreen(bool enabled) -> Result<empty, WaylandWindowError> {
    if (!toplevel_)
        return Err(WaylandWindowError::State);
    if (enabled)
        ffi::xdg_toplevel_set_fullscreen(toplevel_);
    else
        ffi::xdg_toplevel_unset_fullscreen(toplevel_);
    return Ok(empty {});
}

auto WaylandWindow::set_maximized(bool enabled) -> Result<empty, WindowActionError> {
    auto capability = window_capabilities().maximize;
    if (capability.is_none())
        return Err(WindowActionError::Unavailable);
    if (!*capability)
        return Err(WindowActionError::Unsupported);
    if (enabled)
        ffi::xdg_toplevel_set_maximized(toplevel_);
    else
        ffi::xdg_toplevel_unset_maximized(toplevel_);
    return Ok(empty {});
}

auto WaylandWindow::window_capabilities() const -> WindowCapabilities {
    if (!toplevel_)
        return {};
    if (ffi::xdg_toplevel_get_version(toplevel_) < 5)
        return { Some(true), Some(true) };
    return { minimize_capability_, maximize_capability_ };
}

auto WaylandWindow::set_minimum_size(rstd::uint32_t width, rstd::uint32_t height) -> Result<empty, WaylandWindowError> {
    if (!surface_)
        return Err(WaylandWindowError::State);
    if (width > 32768 || height > 32768)
        return Err(WaylandWindowError::InvalidSize);
    ffi::xdg_toplevel_set_min_size(toplevel_, rstd::int32_t(width), rstd::int32_t(height));
    if (!manages_surface_geometry()) {
        auto pacing = frame_pacing_.lock().unwrap();
        // Leave pending frame callbacks for the WSI buffer commit.
        auto feedback = connection_.presentation();
        if (!pacing->callback && !(feedback && feedback->committing()))
            ffi::wl_surface_commit(surface_);
        else
            configure_redraw_ = true;
    }
    minimum_width_ = width;
    minimum_height_ = height;
    return Ok(empty {});
}

void WaylandWindow::deactivate() {
    clear_popup();
    connection_.cancel_activation();
    clear_portal_parent();
    clear_frame_signal();
    clear_resize_frame();
    reset_frame_pacing();
    connection_.input().set_chrome_handler(nullptr, nullptr);
    caption_.cancel();
    (void)connection_.input().set_text_input(None());
    connection_.input().clipboard().close();
}

void WaylandWindow::close() {
    clear_popup();
    connection_.cancel_activation();
    clear_portal_parent();
    connection_.input().close();
    clear_frame_signal();
    clear_resize_frame();
    reset_frame_pacing();
    resize_border_.lock().unwrap()->close();
    appearance_enabled_ = activated_ = false;
    *pending_transparency_.lock().unwrap() = None();
    *committed_geometry_.lock().unwrap() = None();
    prepared_appearance_ = {};
    presented_resize_edges_ = 0;
    *appearance_ack_.lock().unwrap() = None();
    configure_redraw_ = false;
    if (fractional_)
        ffi::fractional_destroy(fractional_);
    if (viewport_)
        ffi::viewport_destroy(viewport_);
    fractional_ = nullptr;
    viewport_ = nullptr;
    if (decoration_)
        ffi::destroy(decoration_);
    decoration_ = nullptr;
    decoration_mode_ = 0;
    if (toplevel_)
        ffi::xdg_toplevel_destroy(toplevel_);
    if (xdg_)
        ffi::xdg_surface_destroy(xdg_);
    if (surface_)
        ffi::wl_surface_destroy(surface_);
    toplevel_ = nullptr;
    xdg_ = nullptr;
    surface_ = nullptr;
    connection_.close();
    configured_ = close_requested_ = fullscreen_ = mode_known_ = suspended_ = false;
    maximized_ = false;
    tiled_ = 0;
    minimize_capability_ = None();
    maximize_capability_ = None();
    menu_capability_ = None();
    chrome_regions_.clear();
    chrome_generation_ = 0;
    incoming_ = {};
    pending_ = None();
    scale_numerator_ = 120;
    scale_failed_ = false;
    minimum_width_ = minimum_height_ = 0;
}
auto WaylandWindow::prepare_wait_group(Vec<ffi::pollfd> &fds, Index &timeout) -> bool {
    auto &input = connection_.input();
    timeout = input.clipboard().wait(input.repeat_wait(timeout));
    if (input.has_input() || has_menu_events() || close_requested_ || configure_redraw_)
        return false;
    auto native = display();
    if (ffi::wl_display_prepare_read(native) != 0)
        return false;
    short events = ffi::POLLIN;
    if (ffi::wl_display_flush(native) < 0) {
        if (ffi::error_number() != ffi::EAGAIN) {
            ffi::wl_display_cancel_read(native);
            return false;
        }
        events |= ffi::POLLOUT;
    }
    fds.push({ ffi::wl_display_get_fd(native), events, 0 });
    return true;
}
void WaylandWindow::cancel_wait_group() { ffi::wl_display_cancel_read(display()); }
} // namespace vui::host::detail
