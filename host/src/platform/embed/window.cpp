module vui.host;
import :platform.embed.window;
import :platform.embed.ffi;
import :platform.linux.ffi;
import :platform.xkb.keys;
import :platform.xkb.text;
import :embed_protocol;
using namespace rstd::prelude;

namespace vui::host::detail {
namespace {
auto embedded_modifiers(rstd::uint32_t bits) -> Modifiers {
    return { bool(bits & embed::modifier_shift), bool(bits & embed::modifier_control), bool(bits & embed::modifier_alt), bool(bits & embed::modifier_meta) };
}
auto embedded_button(rstd::uint32_t button) -> PointerButton {
    switch (button) {
    case 1:
        return PointerButton::Primary;
    case 2:
        return PointerButton::Middle;
    case 3:
        return PointerButton::Secondary;
    case 8:
        return PointerButton::Back;
    case 9:
        return PointerButton::Forward;
    default:
        return PointerButton::None;
    }
}
template <class T>
auto read_message(const void *data, usize size) -> Option<T> {
    if (size < usize(sizeof(T)))
        return None();
    T message;
    rstd::mem::memcpy(&message, data, usize(sizeof(T)));
    return Some(message);
}
} // namespace

auto EmbeddedWindow::open(const char *socket) -> bool {
    if (link_ || !socket)
        return false;
    const int fd = embed_ffi::connect_socket(socket);
    if (fd < 0)
        return false;
    link_ = Some(rstd::sync::Arc<EmbedLink>::make(fd));
    return true;
}

void EmbeddedWindow::deactivate() {
    if (link_)
        (*link_)->close();
    link_ = None();
    configured_ = false;
    input_.clear();
}

void EmbeddedWindow::emit(InputEvent input) {
    dropped_input_ += input_.push(rstd::move(input), usize(0), [&](InputEvent &queued) {
        if (!queued.sample_time.clock) {
            auto now = rstd::time::Instant::now().duration_since_epoch().as_nanos().to_primitive();
            queued.sample_time = { sample_clock_, now > ~Serial {} ? ~Serial {} : Serial(now), 1, TimeOrigin::Received };
        }
        queued.coordinate_generation = revision_ + 1;
    });
}

void EmbeddedWindow::configure(rstd::uint32_t width, rstd::uint32_t height, rstd::uint32_t scale_120) {
    if (!width || !height || width > 32768 || height > 32768 || scale_120 < 60 || scale_120 > 120 * 8)
        return;
    const Size size { Scalar(width), Scalar(height) };
    const Scalar scale = Scalar(scale_120) / 120;
    if (configured_ && size == logical_size_ && scale == scale_)
        return;
    logical_size_ = size;
    scale_ = scale;
    configured_ = true;
    ++revision_;
    (*link_)->set_extent(buffer_extent());
}

auto EmbeddedWindow::buffer_extent() const -> VkExtent2D {
    if (!configured_)
        return {};
    // Rounded like wp_viewport destinations with fractional-scale-v1.
    auto pixels = [&](Scalar logical) {
        return rstd::uint32_t(rstd::cmp::max(rstd::f64(logical * scale_).round().to_primitive(), 1.0));
    };
    return { pixels(logical_size_.width), pixels(logical_size_.height) };
}

auto EmbeddedWindow::surface_info() const -> SurfaceInfo {
    if (!configured_)
        return { .generation = revision_ + 1 };
    const auto pixels = buffer_extent();
    return { logical_size_, scale_, revision_ + 1, Some(PixelSize { Index(pixels.width), Index(pixels.height) }) };
}

void EmbeddedWindow::receive(const void *data, usize size) {
    auto type = read_message<embed::Message>(data, size);
    if (!type)
        return;
    switch (*type) {
    case embed::Message::Configure:
        if (auto message = read_message<embed::Configure>(data, size))
            configure(message->width, message->height, message->scale_120);
        break;
    case embed::Message::Pointer: {
        auto message = read_message<embed::Pointer>(data, size);
        if (!message || !finite(Scalar(message->x)) || !finite(Scalar(message->y)))
            break;
        InputEvent input;
        input.position = { Scalar(message->x), Scalar(message->y) };
        input.modifiers = embedded_modifiers(message->modifiers);
        switch (message->action) {
        case embed::PointerAction::Move:
            input.type = EventType::PointerMove;
            break;
        case embed::PointerAction::Down:
        case embed::PointerAction::Up:
            input.type = message->action == embed::PointerAction::Down ? EventType::PointerDown : EventType::PointerUp;
            input.button = embedded_button(message->button);
            if (input.button == PointerButton::None)
                return;
            break;
        case embed::PointerAction::Enter:
        case embed::PointerAction::Leave:
            pointer_inside_ = message->action == embed::PointerAction::Enter;
            input.type = pointer_inside_ ? EventType::WindowPointerEnter : EventType::WindowPointerLeave;
            break;
        case embed::PointerAction::Wheel:
            if (!finite(Scalar(message->delta_x)) || !finite(Scalar(message->delta_y)))
                return;
            input.type = EventType::Wheel;
            input.scroll_unit = message->unit == embed::WheelUnit::Pixels ? ScrollUnit::Pixels : ScrollUnit::Lines;
            input.scroll_delta = { Scalar(message->delta_x), Scalar(message->delta_y) };
            break;
        default:
            return;
        }
        emit(rstd::move(input));
        break;
    }
    case embed::Message::Key: {
        auto message = read_message<embed::Key>(data, size);
        if (!message)
            break;
        InputEvent input;
        input.type = message->pressed ? EventType::KeyDown : EventType::KeyUp;
        input.key = key_from_symbol(message->keysym);
        input.modifiers = embedded_modifiers(message->modifiers);
        input.repeat = message->pressed && message->repeat;
        emit(rstd::move(input));
        const auto mods = embedded_modifiers(message->modifiers);
        if (message->pressed && text_session_ && !mods.control && !mods.alt && !mods.meta && message->text_length &&
            message->text_length <= sizeof(message->text)) {
            bool invalid {};
            auto text = keyboard_text_from_utf8(message->text, int(message->text_length), invalid);
            if (invalid)
                ++dropped_input_;
            if (text.present()) {
                InputEvent typed;
                typed.type = EventType::TextInput;
                typed.text = rstd::move(text);
                typed.text_session = *text_session_;
                typed.modifiers = mods;
                emit(rstd::move(typed));
            }
        }
        break;
    }
    case embed::Message::Focus:
        if (auto message = read_message<embed::Focus>(data, size)) {
            InputEvent input;
            input.type = message->focused ? EventType::WindowFocusGained : EventType::WindowFocusLost;
            emit(rstd::move(input));
        }
        break;
    case embed::Message::Release:
        if (auto message = read_message<embed::Release>(data, size))
            (*link_)->release(message->generation, message->slot);
        break;
    case embed::Message::Close:
        close_requested_ = true;
        break;
    default:
        break;
    }
}

auto EmbeddedWindow::wait_for_events(Index milliseconds, int wake_fd, bool redraw, int runtime_fd) -> Result<empty, gpu::Error> {
    if (!link_)
        return Err(gpu::Error { gpu::Stage::State });
    const int socket = (*link_)->fd();
    ffi::pollfd descriptors[3] { { socket, ffi::POLLIN, 0 }, { wake_fd, ffi::POLLIN, 0 }, { runtime_fd, ffi::POLLIN, 0 } };
    const int timeout = redraw ? 0 : int(rstd::cmp::min(milliseconds, Index(2147483647)));
    int ready;
    do {
        ready = ffi::poll(descriptors, 3, timeout);
    } while (ready < 0 && ffi::error_number() == ffi::EINTR);
    if (ready < 0)
        return Err(gpu::Error { gpu::Stage::Surface });
    alignas(8) unsigned char packet[256];
    for (;;) {
        auto received = embed_ffi::receive_packet(socket, packet, sizeof(packet));
        if (received == -2)
            break;
        if (received <= 0) {
            // The embedder went away: close like a window whose server disconnected.
            close_requested_ = true;
            (*link_)->close();
            break;
        }
        receive(packet, usize(received));
    }
    if (descriptors[0].revents & ffi::disconnected) {
        close_requested_ = true;
        (*link_)->close();
    }
    return Ok(empty {});
}

void EmbeddedWindow::set_pointer_cursor(Option<PointerCursorState> state) {
    auto shape = state ? Some(state->shape) : None<CursorShape>();
    if (shape == cursor_ || !link_)
        return;
    cursor_ = shape;
    embed::Cursor message;
    if (shape)
        message.shape = *shape == CursorShape::Grab           ? embed::CursorShape::Grab
                        : *shape == CursorShape::Grabbing     ? embed::CursorShape::Grabbing
                        : *shape == CursorShape::PointingHand ? embed::CursorShape::PointingHand
                                                              : embed::CursorShape::Default;
    (void)(*link_)->send(message);
}

auto EmbeddedWindow::set_text_input(Option<TextInputState> state) -> NativeTextInputResult {
    if (state.is_some() && !state->valid())
        return NativeTextInputResult::Failed;
    auto next = state.is_some() ? Some(state->request.session) : None<Serial>();
    if (link_ && next.is_some() != text_session_.is_some()) {
        embed::TextInput message { .active = next.is_some() };
        if (state.is_some()) {
            const auto area = state->request.area;
            message.x = float(area.x);
            message.y = float(area.y);
            message.width = float(area.width);
            message.height = float(area.height);
        }
        (void)(*link_)->send(message);
    }
    text_session_ = next;
    return NativeTextInputResult::Succeeded;
}
} // namespace vui::host::detail
