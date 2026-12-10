module vui.host;
import :platform.x11.state;
import :platform.x11.ffi.xcb;
import vui.render;

namespace vui::host::detail {
using namespace rstd::prelude;

void X11State::query(Query<AtomFlags> &query, ffi::xcb_window_t window, ffi::xcb_atom_t property) {
    if (!query.dirty || query.active || query.ready || !connection_)
        return;
    auto cookie = xcb_->xcb_get_property(connection_, 0, window, property, ffi::XCB_ATOM_ATOM, 0, 1024);
    query.sequence = cookie.sequence;
    query.active = true;
    query.dirty = false;
    xcb_->xcb_flush(connection_);
}

void X11State::receive(Query<AtomFlags> &query, bool supported) {
    if (!query.active || !connection_)
        return;
    void *raw {};
    ffi::xcb_generic_error_t *error {};
    if (!xcb_->xcb_poll_for_reply(connection_, query.sequence, &raw, &error))
        return;
    query.active = false;
    Option<AtomFlags> result;
    auto reply = static_cast<ffi::xcb_get_property_reply_t *>(raw);
    if (!error && reply && !reply->bytes_after &&
        ((reply->type == ffi::XCB_NONE && reply->format == 0) ||
         (reply->type == ffi::XCB_ATOM_ATOM && reply->format == 32))) {
        bool found_state {}, found_fullscreen {}, horizontal {}, vertical {}, move_resize {}, frame_extents {}, edge_constraints {};
        auto length = xcb_->xcb_get_property_value_length(reply);
        auto values = static_cast<const ffi::xcb_atom_t *>(xcb_->xcb_get_property_value(reply));
        if (length >= 0 && length % 4 == 0 && (!length || values)) {
            for (int i {}; i < length / 4; ++i) {
                found_state |= values[i] == state_;
                found_fullscreen |= values[i] == fullscreen_;
                horizontal |= maximized_horizontal_ && values[i] == maximized_horizontal_;
                vertical |= maximized_vertical_ && values[i] == maximized_vertical_;
                move_resize |= move_resize_ && values[i] == move_resize_;
                frame_extents |= frame_extents_ && values[i] == frame_extents_;
                edge_constraints |= edge_constraints_ && values[i] == edge_constraints_;
            }
            const bool applicable = !supported || found_state;
            result = Some(AtomFlags { applicable && found_fullscreen, applicable && horizontal && vertical,
                                      supported && move_resize, supported && frame_extents,
                                      !supported && (found_fullscreen || horizontal || vertical), supported && edge_constraints });
        }
    }
    if (raw)
        ffi::free(raw);
    if (error)
        ffi::free(error);
    query.value = result;
    query.ready = true;
}

void X11State::query_boolean(Query<bool> &query, ffi::xcb_atom_t property, ffi::xcb_atom_t type, unsigned length) {
    if (!property || !query.dirty || query.active || query.ready || !connection_)
        return;
    auto cookie = xcb_->xcb_get_property(connection_, 0, window_, property, type, 0, length);
    query.sequence = cookie.sequence;
    query.active = true;
    query.dirty = false;
    xcb_->xcb_flush(connection_);
}

void X11State::receive_boolean(Query<bool> &query, ffi::xcb_atom_t type, unsigned length,
                               Option<bool> (*decode)(rstd::uint32_t)) {
    if (!query.active || !connection_)
        return;
    void *raw {};
    ffi::xcb_generic_error_t *error {};
    if (!xcb_->xcb_poll_for_reply(connection_, query.sequence, &raw, &error))
        return;
    query.active = false;
    Option<bool> result;
    auto reply = static_cast<ffi::xcb_get_property_reply_t *>(raw);
    if (!error && reply && reply->type == type && reply->format == 32 && !reply->bytes_after &&
        xcb_->xcb_get_property_value_length(reply) == int(length * 4)) {
        auto values = static_cast<const rstd::uint32_t *>(xcb_->xcb_get_property_value(reply));
        if (values)
            result = decode(values[0]);
    }
    if (raw)
        ffi::free(raw);
    if (error)
        ffi::free(error);
    query.value = result;
    query.ready = true;
}

void X11State::receive_minimized() {
    receive_boolean(minimized_query_, wm_state_, 2, [](rstd::uint32_t value) -> Option<bool> {
        return value == 1 || value == 3 ? Some(value == 3) : None<bool>();
    });
}

void X11State::receive_tiled() {
    receive_boolean(tiled_query_, ffi::XCB_ATOM_CARDINAL, 1, [](rstd::uint32_t value) -> Option<bool> {
        // _GTK_EDGE_CONSTRAINTS alternates tiled and resizable bits for each edge.
        constexpr unsigned tiled_edges = 0x55;
        return Some((value & tiled_edges) != 0);
    });
}

template <class T>
void X11State::finish(Query<T> &query, Option<T> &destination) {
    if (!query.ready)
        return;
    if (!query.dirty && destination != query.value) {
        destination = query.value;
        changed_ = true;
    }
    query.value = None();
    query.ready = false;
}

void X11State::event(const ffi::xcb_generic_event_t &event) {
    auto type = event.response_type & 0x7f;
    if (!type) {
        failed_ = true;
        return;
    }
    if (type != ffi::XCB_PROPERTY_NOTIFY)
        return;
    auto &property = *reinterpret_cast<const ffi::xcb_property_notify_event_t *>(&event);
    if (property.window == root_ && property.atom == supported_)
        supported_query_.dirty = true;
    if (property.window == window_ && property.atom == state_)
        state_query_.dirty = true;
    if (property.window == window_ && property.atom == wm_state_)
        minimized_query_.dirty = true;
    if (property.window == window_ && property.atom == edge_constraints_)
        tiled_query_.dirty = true;
}

void X11State::drain_events(unsigned &count) {
    while (count < 32) {
        auto item = deferred_ ? rstd::exchange(deferred_, static_cast<ffi::xcb_generic_event_t *>(nullptr))
                              : xcb_->xcb_poll_for_event(connection_);
        if (!item)
            break;
        event(*item);
        ffi::free(item);
        ++count;
    }
    if (count == 32 && !deferred_)
        deferred_ = xcb_->xcb_poll_for_event(connection_);
}

auto X11State::open(const char *display, ffi::xcb_window_t root, ffi::xcb_window_t window, ffi::xcb_atom_t supported,
                    ffi::xcb_atom_t state, ffi::xcb_atom_t fullscreen, ffi::xcb_atom_t wm_state,
                    ffi::xcb_atom_t maximized_horizontal, ffi::xcb_atom_t maximized_vertical,
                    ffi::xcb_atom_t move_resize, ffi::xcb_atom_t frame_extents, ffi::xcb_atom_t edge_constraints) -> bool {
    if (connection_ || !root || !window || !supported || !state || !fullscreen || !wm_state)
        return false;
    xcb_ = ffi::XcbDispatch::open();
    if (xcb_.is_none())
        return false;
    int screen {};
    connection_ = xcb_->xcb_connect(display, &screen);
    if (!connection_ || xcb_->xcb_connection_has_error(connection_)) {
        close();
        return false;
    }
    root_ = root;
    window_ = window;
    supported_ = supported;
    state_ = state;
    fullscreen_ = fullscreen;
    wm_state_ = wm_state;
    maximized_horizontal_ = maximized_horizontal;
    maximized_vertical_ = maximized_vertical;
    move_resize_ = move_resize;
    frame_extents_ = frame_extents;
    edge_constraints_ = edge_constraints;
    rstd::uint32_t mask = ffi::XCB_EVENT_MASK_PROPERTY_CHANGE;
    xcb_->xcb_change_window_attributes(connection_, root_, ffi::XCB_CW_EVENT_MASK, &mask);
    xcb_->xcb_change_window_attributes(connection_, window_, ffi::XCB_CW_EVENT_MASK, &mask);
    query(supported_query_, root_, supported_);
    query(state_query_, window_, state_);
    query_boolean(minimized_query_, wm_state_, wm_state_, 2);
    query_boolean(tiled_query_, edge_constraints_, ffi::XCB_ATOM_CARDINAL, 1);
    return true;
}

void X11State::dispatch() {
    if (!connection_)
        return;
    unsigned count {};
    drain_events(count);
    receive(supported_query_, true);
    receive(state_query_, false);
    receive_minimized();
    receive_tiled();
    drain_events(count);
    if (!deferred_) {
        finish(supported_query_, supported_flags_);
        finish(state_query_, state_flags_);
        finish(minimized_query_, minimized_);
        finish(tiled_query_, tiled_);
    }
    query(supported_query_, root_, supported_);
    query(state_query_, window_, state_);
    query_boolean(minimized_query_, wm_state_, wm_state_, 2);
    query_boolean(tiled_query_, edge_constraints_, ffi::XCB_ATOM_CARDINAL, 1);
    if (xcb_->xcb_connection_has_error(connection_))
        failed_ = true;
    if (failed_) {
        if (supported_flags_.is_some() || state_flags_.is_some() || minimized_.is_some() || tiled_.is_some())
            changed_ = true;
        supported_flags_ = None();
        state_flags_ = None();
        minimized_ = None();
        tiled_ = None();
    }
}

void X11State::close() {
    if (deferred_)
        ffi::free(deferred_);
    if (connection_)
        xcb_->xcb_disconnect(connection_);
    deferred_ = nullptr;
    connection_ = nullptr;
    root_ = window_ = 0;
    xcb_ = None();
    supported_query_ = {};
    state_query_ = {};
    minimized_query_ = {};
    tiled_query_ = {};
    supported_flags_ = None();
    state_flags_ = None();
    minimized_ = None();
    tiled_ = None();
    changed_ = failed_ = false;
}
} // namespace vui::host::detail
