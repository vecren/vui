module vui.host;
import :platform.input;
import :platform.wayland.input;
import :platform.wayland.popup;
import :platform.wayland.ffi;
import :platform.linux.ffi;
import :platform.linux.chrome;
import :platform.xkb.ffi;
import :platform.xkb;
import :platform.wayland.text;
import :platform.wayland.clipboard;
import vui.render;

namespace vui::host::detail {
using namespace rstd::prelude;
using namespace rstd::literals;

void WaylandInput::emit(InputEvent event) {
    dropped_ += input_.push(rstd::move(event), clipboard_.pending(), [&](InputEvent &queued) {
        if (!queued.sample_time.clock)
            queued.sample_time = { clock_, now_ns(), 1, TimeOrigin::Received };
        queued.modifiers = modifiers_;
        queued.coordinate_generation = content_geometry_ ? content_geometry_->generation : generation_;
        if (trace_input_)
            queued.stamp = input_trace_.stamp();
    });
}

auto WaylandInput::native_time(rstd::uint32_t value) -> SampleTime {
    auto sample = native_clock_.sample(value, now_ns());
    if (sample.discontinuity) {
        InputEvent reset;
        reset.type = EventType::InputReset;
        emit(rstd::move(reset));
    }
    return sample.time;
}

void WaylandInput::cancel_pointer() {
    if (!pointer_buttons_)
        return;
    InputEvent cancel;
    cancel.type = EventType::PointerCancel;
    cancel.device = pointer_device_;
    cancel.position = pointer_position();
    cancel.cancel_reason = CancelReason::Native;
    emit(rstd::move(cancel));
    pointer_buttons_ = 0;
}

void WaylandInput::set_popup(WaylandPopup *popup) {
    flush_axis();
    if (popup) {
        queued_grab_ = delivered_grab_ = None();
        repeat_at_ = None();
        repeat_text_ = TextInput {};
        repeat_text_session_ = None();
        cancel_pointer();
        cancel_contacts();
        (void)chrome_input(ChromeInput::Cancel, pointer_surface_);
        chrome_buttons_ = 0;
    } else if (over_popup()) {
        pointer_surface_ = nullptr;
        pointer_enter_serial_ = cursor_shape_ = 0;
    }
    popup_touch_ = None();
    popup_ = popup;
    (void)update_content_focus();
    update_pointer_cursor();
}

void WaylandInput::popup_pointer(EventType type, Point position, PointerButton button) {
    InputEvent event;
    event.type = type;
    event.button = button;
    event.position = position;
    event.modifiers = modifiers_;
    popup_->input(event);
}

void WaylandInput::flush_axis() {
    if (axis_pending_ && handles_axis()) {
        InputEvent event;
        event.type = EventType::Wheel;
        event.device = pointer_device_;
        event.position = axis_position_;
        if (axis_time_.is_some())
            event.sample_time = *axis_time_;
        if (axis_discrete_) {
            event.scroll_unit = ScrollUnit::Lines;
            event.scroll_delta = axis_steps_;
        } else if (axis_wheel_) {
            event.scroll_unit = ScrollUnit::Lines;
            event.scroll_delta = { axis_pixels_.x / 10, axis_pixels_.y / 10 };
        } else {
            event.scroll_unit = ScrollUnit::Pixels;
            event.scroll_delta = axis_pixels_;
        }
        if (event.scroll_delta.x || event.scroll_delta.y) {
            if (over_popup())
                popup_->input(event);
            else
                emit(rstd::move(event));
        }
    }
    axis_pixels_ = {};
    axis_steps_ = {};
    axis_time_ = None();
    axis_pending_ = axis_discrete_ = axis_value120_ = axis_wheel_ = false;
}

void WaylandInput::emit_pointer_position(EventType type, Option<SampleTime> sample) {
    InputEvent event;
    event.type = type;
    event.device = pointer_device_;
    event.position = pointer_position();
    if (sample)
        event.sample_time = *sample;
    emit(rstd::move(event));
}

auto WaylandInput::update_content_focus() -> bool {
    const bool focused = !popup_ && pointer_surface_ && pointer_surface_ == surface_ &&
                         (pointer_buttons_ || !content_geometry_ || content_geometry_->bounds.contains(position_));
    if (focused == pointer_focused_)
        return false;
    if (!focused)
        flush_axis();
    pointer_focused_ = focused;
    emit_pointer_position(focused ? EventType::WindowPointerEnter : EventType::WindowPointerLeave);
    return true;
}

void WaylandInput::update_content_geometry() {
    auto geometry = content_geometry_source_ ? content_geometry_source_(chrome_context_) : None<WaylandInputGeometry>();
    if (content_geometry_ == geometry)
        return;
    if (content_geometry_ && geometry && content_geometry_->bounds == geometry->bounds) {
        const bool resize_edges_changed = content_geometry_->resize_edges != geometry->resize_edges;
        content_geometry_ = geometry;
        if (resize_edges_changed)
            update_pointer_cursor();
        return;
    }
    const auto previous = pointer_position();
    flush_axis();
    content_geometry_ = geometry;
    text_.set_origin(content_origin());
    if (!update_content_focus() && pointer_focused_ && pointer_position() != previous)
        emit_pointer_position(EventType::PointerMove);
    update_pointer_cursor();
}

void WaylandInput::cancel_contacts() {
    if (popup_touch_ && popup_) {
        popup_touch_ = None();
        popup_->cancel();
    }
    for (auto &item : contacts_) {
        InputEvent event;
        event.type = EventType::PointerCancel;
        event.pointer_kind = PointerKind::Touch;
        event.pointer = item.pointer;
        event.device = touch_device_;
        event.position = content_position(item.position);
        event.cancel_reason = CancelReason::Native;
        emit(rstd::move(event));
    }
    contacts_.clear();
}

void WaylandInput::release_pointer() {
    if (!pointer_)
        return;
    flush_axis();
    (void)chrome_input(ChromeInput::Cancel, pointer_surface_);
    InputEvent event;
    event.type = EventType::DeviceLost;
    event.device = pointer_device_;
    emit(rstd::move(event));
    pointer_device_ = new_session();
    pointer_surface_ = nullptr;
    pointer_focused_ = false;
    pointer_buttons_ = 0;
    chrome_buttons_ = 0;
    pointer_cursor_ = None();
    if (cursor_device_)
        ffi::cursor_destroy(rstd::exchange(cursor_device_, nullptr));
    pointer_enter_serial_ = cursor_shape_ = 0;
    if (ffi::wl_pointer_get_version(pointer_) >= ffi::WL_POINTER_RELEASE_SINCE_VERSION)
        ffi::wl_pointer_release(pointer_);
    else
        ffi::wl_pointer_destroy(pointer_);
    pointer_ = nullptr;
}

void WaylandInput::lose_touch() {
    cancel_contacts();
    InputEvent event;
    event.type = EventType::DeviceLost;
    event.device = touch_device_;
    emit(rstd::move(event));
    touch_device_ = new_session();
}

void WaylandInput::release_touch() {
    if (!touch_)
        return;
    lose_touch();
    if (ffi::wl_touch_get_version(touch_) >= ffi::WL_TOUCH_RELEASE_SINCE_VERSION)
        ffi::wl_touch_release(touch_);
    else
        ffi::wl_touch_destroy(touch_);
    touch_ = nullptr;
}

void WaylandInput::release_keyboard() {
    if (focus_sync_)
        ffi::wl_callback_destroy(rstd::exchange(focus_sync_, nullptr));
    repeat_at_ = None();
    repeat_text_ = TextInput {};
    repeat_text_session_ = None();
    if (keyboard_focused_ || popup_focus_)
        finish_keyboard_leave();
    keyboard_focused_ = false;
    queued_activations_.clear();
    delivered_activations_.clear();
    modifiers_ = {};
    repeat_rate_ = 4;
    repeat_delay_ = 500;
    if (keyboard_) {
        if (ffi::wl_keyboard_get_version(keyboard_) >= ffi::WL_KEYBOARD_RELEASE_SINCE_VERSION)
            ffi::wl_keyboard_release(keyboard_);
        else
            ffi::wl_keyboard_destroy(keyboard_);
        keyboard_ = nullptr;
    }
    compose_.clear();
    if (key_state_)
        xkb().xkb_state_unref(key_state_);
    if (keymap_)
        xkb().xkb_keymap_unref(keymap_);
    if (key_context_)
        xkb().xkb_context_unref(key_context_);
    key_state_ = nullptr;
    keymap_ = nullptr;
    key_context_ = nullptr;
}

void WaylandInput::capabilities(void *data, ffi::wl_seat *seat, rstd::uint32_t caps) {
    auto &self = *static_cast<WaylandInput *>(data);
    if ((caps & ffi::WL_SEAT_CAPABILITY_POINTER) && !self.pointer_) {
        self.pointer_ = ffi::wl_seat_get_pointer(seat);
        if (!self.pointer_ || ffi::wl_pointer_add_listener(self.pointer_, &self.pointer_listener_, &self))
            self.failed_ = true;
    } else if (!(caps & ffi::WL_SEAT_CAPABILITY_POINTER))
        self.release_pointer();
    if ((caps & ffi::WL_SEAT_CAPABILITY_TOUCH) && !self.touch_) {
        self.touch_ = ffi::wl_seat_get_touch(seat);
        if (!self.touch_ || ffi::wl_touch_add_listener(self.touch_, &self.touch_listener_, &self))
            self.failed_ = true;
    } else if (!(caps & ffi::WL_SEAT_CAPABILITY_TOUCH))
        self.release_touch();
    if ((caps & ffi::WL_SEAT_CAPABILITY_KEYBOARD) && !self.keyboard_) {
        self.keyboard_ = ffi::wl_seat_get_keyboard(seat);
        if (!self.keyboard_ || ffi::wl_keyboard_add_listener(self.keyboard_, &self.keyboard_listener_, &self))
            self.failed_ = true;
    } else if (!(caps & ffi::WL_SEAT_CAPABILITY_KEYBOARD))
        self.release_keyboard();
}

void WaylandInput::enter(void *data, ffi::wl_pointer *, rstd::uint32_t serial, ffi::wl_surface *surface, ffi::wl_fixed_t x,
                         ffi::wl_fixed_t y) {
    auto &self = *static_cast<WaylandInput *>(data);
    self.update_content_geometry();
    const bool popup = self.popup_ && self.popup_->surface() == surface;
    self.pointer_surface_ = (surface && surface == self.surface_) || popup || self.is_resize_surface(surface) ? surface : nullptr;
    if (!self.pointer_surface_)
        return;
    self.position_ = { ffi::wl_fixed_to_double(x), ffi::wl_fixed_to_double(y) };
    self.pointer_enter_serial_ = serial;
    self.cursor_shape_ = 0;
    self.pointer_cursor_ = None();
    if (popup)
        self.popup_pointer(EventType::PointerMove, self.position_);
    (void)self.update_content_focus();
    self.update_pointer_cursor();
}

void WaylandInput::leave(void *data, ffi::wl_pointer *, rstd::uint32_t, ffi::wl_surface *surface) {
    auto &self = *static_cast<WaylandInput *>(data);
    if (!surface || surface != self.pointer_surface_)
        return;
    self.flush_axis();
    if (self.over_popup())
        self.popup_pointer(EventType::PointerMove, { -1, -1 });
    else
        (void)self.chrome_input(ChromeInput::Cancel, surface);
    if (self.pointer_focused_) {
        self.cancel_pointer();
        self.emit_pointer_position(EventType::WindowPointerLeave);
    }
    self.pointer_surface_ = nullptr;
    self.pointer_focused_ = false;
    self.chrome_buttons_ = 0;
    self.pointer_cursor_ = None();
    self.pointer_enter_serial_ = self.cursor_shape_ = 0;
}

void WaylandInput::motion(void *data, ffi::wl_pointer *, rstd::uint32_t time, ffi::wl_fixed_t x, ffi::wl_fixed_t y) {
    auto &self = *static_cast<WaylandInput *>(data);
    self.update_content_geometry();
    if (!self.pointer_surface_)
        return;
    self.position_ = { ffi::wl_fixed_to_double(x), ffi::wl_fixed_to_double(y) };
    if (self.popup_) {
        if (self.over_popup())
            self.popup_pointer(EventType::PointerMove, self.position_);
        return;
    }
    const bool focus_changed = self.update_content_focus();
    if ((self.chrome_buttons_ & 1u) &&
        self.chrome_input(ChromeInput::Move, self.pointer_surface_, self.pointer_position()))
        return;
    self.update_pointer_cursor();
    if (self.pointer_focused_ && !focus_changed)
        self.emit_pointer_position(EventType::PointerMove, Some(self.native_time(time)));
}

void WaylandInput::button(void *data, ffi::wl_pointer *, rstd::uint32_t serial, rstd::uint32_t time,
                          rstd::uint32_t button, rstd::uint32_t state) {
    auto &self = *static_cast<WaylandInput *>(data);
    self.update_content_geometry();
    if (!self.pointer_surface_ ||
        (state != ffi::WL_POINTER_BUTTON_STATE_PRESSED && state != ffi::WL_POINTER_BUTTON_STATE_RELEASED))
        return;
    InputEvent event;
    event.button = button == ffi::BTN_LEFT     ? PointerButton::Primary
                   : button == ffi::BTN_RIGHT  ? PointerButton::Secondary
                   : button == ffi::BTN_MIDDLE ? PointerButton::Middle
                   : button == ffi::BTN_SIDE   ? PointerButton::Back
                   : button == ffi::BTN_EXTRA  ? PointerButton::Forward
                                               : PointerButton::None;
    if (event.button == PointerButton::None)
        return;
    if (self.popup_) {
        const bool down = state == ffi::WL_POINTER_BUTTON_STATE_PRESSED;
        if (self.over_popup())
            self.popup_pointer(down ? EventType::PointerDown : EventType::PointerUp, self.position_, event.button);
        else if (down)
            self.popup_->cancel();
        return;
    }
    auto mask = 1u << (unsigned(event.button) - 1);
    if (state == ffi::WL_POINTER_BUTTON_STATE_PRESSED) {
        self.chrome_buttons_ &= ~mask;
        if (!self.pointer_buttons_ &&
            self.chrome_input(ChromeInput::Press, self.pointer_surface_, self.pointer_position(), event.button, serial, time)) {
            self.chrome_buttons_ |= mask;
            return;
        }
        if (!self.pointer_focused_)
            return;
        self.queued_grab_ = Some(serial);
        self.pointer_buttons_ |= mask;
    } else {
        if (self.chrome_buttons_ & mask) {
            self.chrome_buttons_ &= ~mask;
            (void)self.chrome_input(ChromeInput::Release, self.pointer_surface_, self.pointer_position(), event.button, serial, time);
            self.update_pointer_cursor();
            return;
        }
        if (!(self.pointer_buttons_ & mask))
            return;
        self.pointer_buttons_ &= ~mask;
    }
    event.type = state == ffi::WL_POINTER_BUTTON_STATE_PRESSED ? EventType::PointerDown : EventType::PointerUp;
    event.device = self.pointer_device_;
    event.position = self.pointer_position();
    event.sample_time = self.native_time(time);
    event.activation = self.activation(serial);
    self.emit(rstd::move(event));
    (void)self.update_content_focus();
    self.update_pointer_cursor();
}

void WaylandInput::axis(void *data, ffi::wl_pointer *pointer, rstd::uint32_t time, rstd::uint32_t axis,
                        ffi::wl_fixed_t value) {
    auto &self = *static_cast<WaylandInput *>(data);
    self.update_content_geometry();
    if (!self.handles_axis())
        return;
    if (axis == ffi::WL_POINTER_AXIS_HORIZONTAL_SCROLL)
        self.axis_pixels_.x += ffi::wl_fixed_to_double(value);
    else if (axis == ffi::WL_POINTER_AXIS_VERTICAL_SCROLL)
        self.axis_pixels_.y += ffi::wl_fixed_to_double(value);
    else
        return;
    self.axis_time_ = Some(self.native_time(time));
    self.axis_position_ = self.pointer_position();
    self.axis_pending_ = true;
    if (ffi::wl_pointer_get_version(pointer) < ffi::WL_POINTER_FRAME_SINCE_VERSION)
        self.flush_axis();
}

void WaylandInput::axis_discrete(void *data, ffi::wl_pointer *, rstd::uint32_t axis, rstd::int32_t value) {
    auto &self = *static_cast<WaylandInput *>(data);
    self.update_content_geometry();
    if (!self.handles_axis() || self.axis_value120_)
        return;
    self.axis_discrete_ = true;
    if (axis == ffi::WL_POINTER_AXIS_HORIZONTAL_SCROLL)
        self.axis_steps_.x += value;
    else if (axis == ffi::WL_POINTER_AXIS_VERTICAL_SCROLL)
        self.axis_steps_.y += value;
}

void WaylandInput::axis_value120(void *data, ffi::wl_pointer *, rstd::uint32_t axis, rstd::int32_t value) {
    auto &self = *static_cast<WaylandInput *>(data);
    self.update_content_geometry();
    if (!self.handles_axis())
        return;
    if (!self.axis_value120_)
        self.axis_steps_ = {};
    self.axis_value120_ = self.axis_discrete_ = true;
    if (axis == ffi::WL_POINTER_AXIS_HORIZONTAL_SCROLL)
        self.axis_steps_.x += Scalar(value) / 120;
    else if (axis == ffi::WL_POINTER_AXIS_VERTICAL_SCROLL)
        self.axis_steps_.y += Scalar(value) / 120;
}

void WaylandInput::touch_down(void *data, ffi::wl_touch *, rstd::uint32_t serial, rstd::uint32_t time,
                              ffi::wl_surface *surface, rstd::int32_t id, ffi::wl_fixed_t x, ffi::wl_fixed_t y) {
    auto &self = *static_cast<WaylandInput *>(data);
    self.update_content_geometry();
    if (self.popup_) {
        if (surface != self.popup_->surface())
            self.popup_->cancel();
        else if (!self.popup_touch_) {
            self.popup_touch_ = Some(id);
            self.popup_contact_ = { ffi::wl_fixed_to_double(x), ffi::wl_fixed_to_double(y) };
            self.popup_pointer(EventType::PointerDown, self.popup_contact_, PointerButton::Primary);
        }
        return;
    }
    const bool main = surface && surface == self.surface_;
    if ((!main && !self.is_resize_surface(surface)) || self.contact(id))
        return;
    Point pos { ffi::wl_fixed_to_double(x), ffi::wl_fixed_to_double(y) };
    const auto content_pos = main ? self.content_position(pos) : pos;
    if (self.contacts_.is_empty() && !self.pointer_buttons_ &&
        self.chrome_input(ChromeInput::TouchPress, surface, content_pos, PointerButton::Primary, serial, time))
        return;
    if (!main || (self.content_geometry_ && !self.content_geometry_->bounds.contains(pos)))
        return;
    if (self.contacts_.len() >= usize(32) || self.next_contact_ == ~Index {}) {
        ++self.dropped_;
        return;
    }
    self.queued_grab_ = Some(serial);
    auto pointer = self.next_contact_++;
    self.contacts_.push({ id, pointer, pos });
    InputEvent event;
    event.type = EventType::PointerDown;
    event.pointer_kind = PointerKind::Touch;
    event.device = self.touch_device_;
    event.pointer = pointer;
    event.position = content_pos;
    event.sample_time = self.native_time(time);
    event.activation = self.activation(serial);
    self.emit(rstd::move(event));
}

void WaylandInput::touch_up(void *data, ffi::wl_touch *, rstd::uint32_t serial, rstd::uint32_t time, rstd::int32_t id) {
    auto &self = *static_cast<WaylandInput *>(data);
    self.update_content_geometry();
    if (self.popup_ && self.popup_touch_ == Some(id)) {
        self.popup_touch_ = None();
        self.popup_pointer(EventType::PointerUp, self.popup_contact_, PointerButton::Primary);
        return;
    }
    auto contact = self.contact(id);
    if (!contact)
        return;
    InputEvent event;
    event.type = EventType::PointerUp;
    event.pointer_kind = PointerKind::Touch;
    event.device = self.touch_device_;
    event.pointer = contact->pointer;
    event.position = self.content_position(contact->position);
    event.sample_time = self.native_time(time);
    event.activation = self.activation(serial);
    self.emit(rstd::move(event));
    self.contacts_.retain([&](const Contact &item) {
        return item.native != id;
    });
}

void WaylandInput::touch_motion(void *data, ffi::wl_touch *, rstd::uint32_t time, rstd::int32_t id, ffi::wl_fixed_t x,
                                ffi::wl_fixed_t y) {
    auto &self = *static_cast<WaylandInput *>(data);
    self.update_content_geometry();
    if (self.popup_ && self.popup_touch_ == Some(id)) {
        self.popup_contact_ = { ffi::wl_fixed_to_double(x), ffi::wl_fixed_to_double(y) };
        self.popup_pointer(EventType::PointerMove, self.popup_contact_);
        return;
    }
    auto contact = self.contact(id);
    if (!contact)
        return;
    contact->position = { ffi::wl_fixed_to_double(x), ffi::wl_fixed_to_double(y) };
    InputEvent event;
    event.type = EventType::PointerMove;
    event.pointer_kind = PointerKind::Touch;
    event.device = self.touch_device_;
    event.pointer = contact->pointer;
    event.position = self.content_position(contact->position);
    event.sample_time = self.native_time(time);
    self.emit(rstd::move(event));
}

auto WaylandInput::keyboard_text(rstd::uint32_t code, bool feed_compose, bool &composed) -> TextInput {
    composed = false;
    if (!keyboard_focused_ || !key_state_ || text_.session().is_none())
        return {};
    if (text_.composing() || modifiers_.control || modifiers_.alt || modifiers_.meta) {
        reset_compose();
        return {};
    }
    auto symbol = xkb().xkb_state_key_get_one_sym(key_state_, code + 8);
    if (feed_compose) {
        auto status = compose_.feed(symbol);
        if (status == ComposeResult::Pending)
            return {};
        composed = status == ComposeResult::Composed;
    }
    char bytes[4096] {};
    int size = composed ? compose_.utf8(bytes, sizeof(bytes))
                        : xkb().xkb_state_key_get_utf8(key_state_, code + 8, bytes, sizeof(bytes));
    if (size <= 0 || size >= int(sizeof(bytes)))
        return {};
    bool invalid {};
    auto result = keyboard_text_from_utf8(bytes, size, invalid);
    if (invalid)
        ++dropped_;
    return result;
}

void WaylandInput::emit_keyboard_text(const TextInput &text, Option<Serial> session, Option<SampleTime> time) {
    if (!text.present() || session.is_none() || modifiers_.control || modifiers_.alt || modifiers_.meta)
        return;
    InputEvent event;
    event.type = EventType::TextInput;
    event.text = text;
    event.text_session = *session;
    if (time.is_some())
        event.sample_time = *time;
    emit(rstd::move(event));
}

void WaylandInput::keyboard_keymap(void *data, ffi::wl_keyboard *, rstd::uint32_t format, rstd::int32_t fd,
                                   rstd::uint32_t size) {
    auto &self = *static_cast<WaylandInput *>(data);
    if (format != ffi::WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || !size || size > 16 * 1024 * 1024) {
        ffi::close(fd);
        return;
    }
    if (!self.load()) {
        ffi::close(fd);
        self.failed_ = true;
        return;
    }
    void *mapping = ffi::mmap(nullptr, size, ffi::PROT_READ, ffi::MAP_PRIVATE, fd, 0);
    ffi::close(fd);
    if (ffi::map_failed(mapping)) {
        self.failed_ = true;
        return;
    }
    if (!self.key_context_)
        self.key_context_ = self.xkb().xkb_context_new(ffi::XKB_CONTEXT_NO_FLAGS);
    auto keymap =
        self.key_context_
            ? self.xkb().xkb_keymap_new_from_buffer(self.key_context_, static_cast<const char *>(mapping), size, ffi::XKB_KEYMAP_FORMAT_TEXT_V1, ffi::XKB_KEYMAP_COMPILE_NO_FLAGS)
            : nullptr;
    ffi::munmap(mapping, size);
    if (!keymap) {
        self.failed_ = true;
        return;
    }
    auto state = self.xkb().xkb_state_new(keymap);
    if (!state) {
        self.xkb().xkb_keymap_unref(keymap);
        self.failed_ = true;
        return;
    }
    if (self.key_state_)
        self.xkb().xkb_state_unref(self.key_state_);
    if (self.keymap_)
        self.xkb().xkb_keymap_unref(self.keymap_);
    self.keymap_ = keymap;
    self.key_state_ = state;
    self.repeat_at_ = None();
    self.modifiers_ = {};
    self.repeat_text_ = TextInput {};
    self.repeat_text_session_ = None();
    self.key_group_ = 0;
    self.create_compose();
}

void WaylandInput::keyboard_enter(void *data, ffi::wl_keyboard *, rstd::uint32_t, ffi::wl_surface *surface,
                                  ffi::wl_array *) {
    auto &self = *static_cast<WaylandInput *>(data);
    if (!surface || surface != self.surface_)
        return;
    self.keyboard_focused_ = true;
    if (rstd::exchange(self.popup_focus_, false))
        return;
    self.clipboard_.gained_focus();
    InputEvent event;
    event.type = EventType::WindowFocusGained;
    self.emit(rstd::move(event));
}

void WaylandInput::keyboard_leave(void *data, ffi::wl_keyboard *, rstd::uint32_t, ffi::wl_surface *surface) {
    auto &self = *static_cast<WaylandInput *>(data);
    if (!self.keyboard_focused_ || surface != self.surface_)
        return;
    self.repeat_at_ = None();
    self.keyboard_focused_ = false;
    self.queued_grab_ = self.delivered_grab_ = None();
    if (self.popup_ && !self.popup_->grabbed())
        self.popup_->cancel();
    self.queued_activations_.clear();
    self.delivered_activations_.clear();
    self.repeat_text_ = TextInput {};
    self.repeat_text_session_ = None();
    self.reset_compose();
    if ((self.popup_ && self.popup_->grabbed()) || self.focus_sync_) {
        self.popup_focus_ = true;
        return;
    }
    self.finish_keyboard_leave();
}

void WaylandInput::finish_keyboard_leave() {
    popup_focus_ = false;
    InputEvent event;
    event.type = EventType::WindowFocusLost;
    emit(rstd::move(event));
    clipboard_.lost_focus();
    modifiers_ = {};
}

void WaylandInput::focus_synced(void *data, ffi::wl_callback *, rstd::uint32_t) {
    auto &self = *static_cast<WaylandInput *>(data);
    if (self.focus_sync_)
        ffi::wl_callback_destroy(rstd::exchange(self.focus_sync_, nullptr));
    if (self.popup_focus_ && !(self.popup_ && self.popup_->grabbed()))
        self.finish_keyboard_leave();
}

void WaylandInput::check_popup_focus(ffi::wl_display *display) {
    // A grab can temporarily move keyboard focus into the popup. Allow the
    // compositor to return it after xdg_popup.destroy before notifying controls.
    if (focus_sync_)
        ffi::wl_callback_destroy(rstd::exchange(focus_sync_, nullptr));
    focus_sync_ = ffi::wl_display_sync(display);
    if (!focus_sync_ || ffi::wl_callback_add_listener(focus_sync_, &focus_listener_, this))
        focus_synced(this, focus_sync_, 0);
}

void WaylandInput::emit_key(rstd::uint32_t code, bool pressed, bool repeat, Serial token, Option<SampleTime> time) {
    InputEvent event;
    event.type = pressed ? EventType::KeyDown : EventType::KeyUp;
    event.repeat = repeat;
    event.activation = token;
    if (time.is_some())
        event.sample_time = *time;
    if (key_state_)
        event.key = key_from_symbol(xkb().xkb_state_key_get_one_sym(key_state_, code + 8));
    emit(rstd::move(event));
}

void WaylandInput::keyboard_key(void *data, ffi::wl_keyboard *, rstd::uint32_t serial, rstd::uint32_t time,
                                rstd::uint32_t code, rstd::uint32_t state) {
    auto &self = *static_cast<WaylandInput *>(data);
    if ((!self.keyboard_focused_ && !self.popup_) || code > ~rstd::uint32_t {} - 8 ||
        (state != ffi::WL_KEYBOARD_KEY_STATE_PRESSED && state != ffi::WL_KEYBOARD_KEY_STATE_RELEASED))
        return;
    bool pressed = state == ffi::WL_KEYBOARD_KEY_STATE_PRESSED;
    if (self.popup_) {
        if (pressed && self.key_state_) {
            InputEvent event;
            event.type = EventType::KeyDown;
            event.key = key_from_symbol(self.xkb().xkb_state_key_get_one_sym(self.key_state_, code + 8));
            event.modifiers = self.modifiers_;
            self.popup_->input(event);
        }
        return;
    }
    if (pressed)
        self.queued_grab_ = Some(serial);
    auto sample = self.native_time(time);
    self.emit_key(code, pressed, false, self.activation(serial), Some(sample));
    bool composed {};
    TextInput text;
    auto text_session = self.text_.session();
    if (pressed) {
        text = self.keyboard_text(code, true, composed);
        self.emit_keyboard_text(text, text_session, Some(sample));
    }
    if (pressed && self.keymap_ && self.repeat_rate_ > 0 && self.xkb().xkb_keymap_key_repeats(self.keymap_, code + 8)) {
        self.repeat_key_ = code;
        self.repeat_text_ = rstd::move(text);
        self.repeat_text_session_ = text_session;
        self.repeat_composed_ = composed;
        auto now = now_ns();
        auto delay = Serial(self.repeat_delay_ > 0 ? self.repeat_delay_ : 0) * 1'000'000;
        self.repeat_at_ = Some(delay > ~Serial {} - now ? ~Serial {} : now + delay);
    } else if (!pressed && self.repeat_at_.is_some() && self.repeat_key_ == code) {
        self.repeat_at_ = None();
        self.repeat_text_ = TextInput {};
        self.repeat_text_session_ = None();
    }
}

void WaylandInput::keyboard_modifiers(void *data, ffi::wl_keyboard *, rstd::uint32_t, rstd::uint32_t depressed,
                                      rstd::uint32_t latched, rstd::uint32_t locked, rstd::uint32_t group) {
    auto &self = *static_cast<WaylandInput *>(data);
    if (!self.key_state_)
        return;
    self.xkb().xkb_state_update_mask(self.key_state_, depressed, latched, locked, 0, 0, group);
    auto active = [&](const char *name) {
        return self.xkb().xkb_state_mod_name_is_active(self.key_state_, name, ffi::XKB_STATE_MODS_EFFECTIVE) > 0;
    };
    self.modifiers_ = { active(ffi::XKB_MOD_NAME_SHIFT), active(ffi::XKB_MOD_NAME_CTRL), active(ffi::XKB_MOD_NAME_ALT), active(ffi::XKB_MOD_NAME_LOGO) };
    if (group != self.key_group_) {
        self.key_group_ = group;
        self.reset_compose();
    }
    if (self.repeat_at_.is_some() && !self.repeat_composed_ && self.repeat_text_session_ == self.text_.session()) {
        bool composed {};
        self.repeat_text_ = self.keyboard_text(self.repeat_key_, false, composed);
    }
}

void WaylandInput::keyboard_repeat_info(void *data, ffi::wl_keyboard *, rstd::int32_t rate, rstd::int32_t delay) {
    auto &self = *static_cast<WaylandInput *>(data);
    self.repeat_rate_ = rate > 0 ? rate : 0;
    self.repeat_delay_ = delay > 0 ? delay : 0;
    if (!self.repeat_rate_)
        self.repeat_at_ = None();
}

auto WaylandInput::load() -> bool {
    if (xkb_api_.is_some())
        return true;
    auto loaded = ffi::XkbDispatch::open();
    if (loaded.is_err())
        return false;
    xkb_api_ = Some(rstd::move(loaded).unwrap());
    return true;
}

void WaylandInput::bind_cursor(ffi::wl_registry *registry, rstd::uint32_t name) {
    if (cursor_manager_)
        return;
    cursor_manager_ = static_cast<ffi::wp_cursor_shape_manager_v1 *>(
        ffi::wl_registry_bind(registry, name, &ffi::wp_cursor_shape_manager_v1_interface, 1));
    if (cursor_manager_) {
        cursor_manager_name_ = name;
        update_pointer_cursor();
    }
}

void WaylandInput::close_cursor() {
    if (cursor_device_)
        ffi::cursor_destroy(rstd::exchange(cursor_device_, nullptr));
    if (cursor_manager_)
        ffi::cursor_destroy(rstd::exchange(cursor_manager_, nullptr));
    cursor_manager_name_ = cursor_shape_ = 0;
}

void WaylandInput::set_pointer_cursor(Option<PointerCursorState> state) {
    pointer_cursor_ = state;
    update_pointer_cursor();
}

void WaylandInput::update_pointer_cursor() {
    if (!cursor_manager_ || !pointer_ || !pointer_surface_)
        return;
    if (!cursor_device_)
        cursor_device_ = ffi::cursor_pointer(cursor_manager_, pointer_);
    if (!cursor_device_)
        return;
    auto shape = ffi::WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    if (pointer_focused_ && pointer_cursor_) {
        if (pointer_cursor_->shape == CursorShape::PointingHand)
            shape = ffi::WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER;
        else if (pointer_cursor_->shape == CursorShape::Text)
            shape = ffi::WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT;
        else if (pointer_cursor_->shape == CursorShape::Grab)
            shape = ffi::WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB;
        else if (pointer_cursor_->shape == CursorShape::Grabbing)
            shape = ffi::WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRABBING;
    }
    const auto edges = !popup_ && !pointer_buttons_ && resize_edges_
                           ? resize_edges_(chrome_context_, pointer_surface_, pointer_position(), geometry_for(pointer_surface_))
                           : 0u;
    switch (edges) {
    case ChromeTop:
    case ChromeBottom:
        shape = ffi::WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE;
        break;
    case ChromeLeft:
    case ChromeRight:
        shape = ffi::WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE;
        break;
    case ChromeTop | ChromeRight:
    case ChromeBottom | ChromeLeft:
        shape = ffi::WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE;
        break;
    case ChromeTop | ChromeLeft:
    case ChromeBottom | ChromeRight:
        shape = ffi::WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE;
        break;
    }
    if (cursor_shape_ != unsigned(shape)) {
        ffi::cursor_shape(cursor_device_, pointer_enter_serial_, shape);
        cursor_shape_ = unsigned(shape);
    }
}

void WaylandInput::bind(ffi::wl_registry *registry, rstd::uint32_t name, rstd::uint32_t version) {
    if (seat_)
        return;
    seat_ = static_cast<ffi::wl_seat *>(
        ffi::wl_registry_bind(registry, name, &ffi::wl_seat_interface, version < 8 ? version : 8));
    if (!seat_ || ffi::wl_seat_add_listener(seat_, &seat_listener_, this)) {
        failed_ = true;
        return;
    }
    seat_name_ = name;
    text_.set_seat(seat_);
    clipboard_.set_seat(seat_);
}

void WaylandInput::close_seat() {
    if (popup_)
        popup_->cancel();
    queued_grab_ = delivered_grab_ = None();
    text_.set_seat(nullptr);
    release_pointer();
    release_touch();
    release_keyboard();
    clipboard_.set_seat(nullptr);
    if (seat_) {
        if (ffi::wl_seat_get_version(seat_) >= ffi::WL_SEAT_RELEASE_SINCE_VERSION)
            ffi::wl_seat_release(seat_);
        else
            ffi::wl_seat_destroy(seat_);
    }
    seat_ = nullptr;
    seat_name_ = 0;
}

auto WaylandInput::request_clipboard(Serial id, ClipboardRead read) -> Result<empty, ClipboardError> {
    if (!keyboard_focused_)
        return Err(ClipboardError::Unavailable);
    if (!input_.can_reserve(clipboard_.pending()))
        return Err(ClipboardError::Limit);
    return clipboard_.request(id, read);
}

auto WaylandInput::request_clipboard_write(Serial id, Serial token, ref<str> text) -> Result<empty, ClipboardError> {
    if (!keyboard_focused_ || !token)
        return Err(ClipboardError::Unavailable);
    if (!input_.can_reserve(clipboard_.pending()))
        return Err(ClipboardError::Limit);
    for (const auto &entry : delivered_activations_)
        if (entry.token == token)
            return clipboard_.write(id, entry.serial, text);
    return Err(ClipboardError::Unavailable);
}

auto WaylandInput::set_text_input(Option<TextInputState> state) -> NativeTextInputResult {
    update_content_geometry();
    auto previous = text_.session();
    auto result = text_.set_state(rstd::move(state));
    if (previous != text_.session()) {
        reset_compose();
        repeat_text_ = TextInput {};
        repeat_text_session_ = None();
    }
    if (result == NativeTextInputResult::Unsupported && keyboard_ && key_state_ && text_.session().is_some())
        return NativeTextInputResult::Succeeded;
    return result;
}

auto WaylandInput::capture(bool enabled) const -> NativeCaptureResult {
    if (!enabled)
        return NativeCaptureResult::Succeeded;
    return pointer_ && pointer_focused_ && pointer_buttons_ ? NativeCaptureResult::Succeeded
                                                            : NativeCaptureResult::Unsupported;
}

auto WaylandInput::repeat_wait(Index milliseconds) const -> Index {
    if (repeat_at_.is_none())
        return milliseconds;
    auto now = now_ns();
    if (*repeat_at_ <= now)
        return 0;
    auto delta = *repeat_at_ - now;
    auto delay = delta / 1'000'000 + (delta % 1'000'000 != 0);
    return delay < milliseconds ? Index(delay) : milliseconds;
}

void WaylandInput::pump_repeat() {
    if (repeat_at_.is_none() || !keyboard_focused_ || repeat_rate_ <= 0)
        return;
    auto now = now_ns();
    auto interval = Serial(1'000'000'000) / Serial(repeat_rate_);
    if (!interval)
        interval = 1;
    unsigned count {};
    while (repeat_at_.is_some() && *repeat_at_ <= now && count++ < 32) {
        emit_key(repeat_key_, true, true);
        if (text_.composing()) {
            reset_compose();
            repeat_text_ = TextInput {};
            repeat_text_session_ = None();
        }
        if (repeat_text_session_ == text_.session())
            emit_keyboard_text(repeat_text_, repeat_text_session_);
        auto previous = *repeat_at_;
        repeat_at_ = previous > ~Serial {} - interval ? None<Serial>() : Some(previous + interval);
    }
    if (repeat_at_.is_some() && *repeat_at_ <= now) {
        auto skipped = (now - *repeat_at_) / interval + 1;
        dropped_ += rstd::min(skipped, ~Serial {} - dropped_);
        repeat_at_ = now > ~Serial {} - interval ? None<Serial>() : Some(now + interval);
    }
}
} // namespace vui::host::detail
