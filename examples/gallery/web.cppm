module;
#include <rstd/macro.hpp>
export module vui.examples.gallery.app:web;
import vui.examples.gallery;
import vui.host;
import wasmto;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vui;
using wasmto::JsValue;
using wasmto::JsError;

namespace {
auto modifiers(u32 flags) -> Modifiers {
    const auto value = flags.to_primitive();
    return { bool(value & 1), bool(value & 2), bool(value & 4), bool(value & 8) };
}

auto keyboard_key(ref<str> name) -> Key {
    struct NamedKey {
        ref<str> name;
        Key key;
    };
    constexpr NamedKey keys[] = {
        { "Tab"_str, Key::Tab },
        { "Enter"_str, Key::Enter },
        { " "_str, Key::Space },
        { "Escape"_str, Key::Escape },
        { "ArrowLeft"_str, Key::Left },
        { "ArrowRight"_str, Key::Right },
        { "ArrowUp"_str, Key::Up },
        { "ArrowDown"_str, Key::Down },
        { "Home"_str, Key::Home },
        { "End"_str, Key::End },
        { "PageUp"_str, Key::PageUp },
        { "PageDown"_str, Key::PageDown },
        { "Backspace"_str, Key::Backspace },
        { "Delete"_str, Key::Delete }
    };
    for (const auto &item : keys)
        if (item.name == name)
            return item.key;
    if (name->len() == usize(1)) {
        const auto ch = name->as_bytes()[usize()].to_primitive();
        if (ch >= 'A' && ch <= 'Z')
            return Key(unsigned(Key::A) + ch - 'A');
        if (ch >= 'a' && ch <= 'z')
            return Key(unsigned(Key::A) + ch - 'a');
    }
    return Key::Unknown;
}

auto cursor_name(const Option<PointerCursorState> &cursor) -> ref<str> {
    if (cursor) {
        switch (cursor->shape) {
        case CursorShape::PointingHand:
            return "pointer"_str;
        case CursorShape::Grab:
            return "grab"_str;
        case CursorShape::Grabbing:
            return "grabbing"_str;
        default:
            break;
        }
    }
    return "default"_str;
}
}

export namespace gallery {
class [[wasmto::object]] GalleryWindow {
    using View = examples::gallery::View;
    host::Window window_ { MutationReporting::ErrorsOnly };
    Option<Box<View>> view_;

    auto resize(Size size) -> Result<empty, JsError> {
        rstd_try(window_.resize(size));
        auto changed = (*view_)->resize(size, { 0, 0, size.width, size.height });
        if (!changed)
            return Err(JsError(JsValue::error("Could not resize Vui Gallery"_str)));
        return Ok(empty {});
    }

  public:
    [[wasmto::method(factory)]]
    static auto create(JsValue gpu, JsValue device, JsValue context, double width, double height)
        -> Result<wasmto::Owned<GalleryWindow>, JsError> {
        host::install_clock();
        auto app = wasmto::Owned<GalleryWindow>::make();
        auto &self = app.get();
        rstd_try(self.window_.open(wasmto::web::GPU(rstd::move(gpu)), wasmto::web::GPUDevice(rstd::move(device)), wasmto::web::GPUCanvasContext(rstd::move(context)), { width, height }, usize(2)));
        auto &session = self.window_.session();
        session.input().set_navigation(TabNavigation {});
        self.view_ = Some(Box<View>::make(session));
        if ((*self.view_)->mount().is_err())
            return Err(JsError(JsValue::error("Could not mount Vui Gallery"_str)));
        rstd_try(self.resize({ width, height }));
        return Ok(rstd::move(app));
    }

    [[wasmto::method]]
    void pointer(u32 phase, u32 id, u32 kind, double x, double y, u32 button, u32 flags) {
        constexpr EventType types[] = { EventType::PointerDown, EventType::PointerMove, EventType::PointerUp, EventType::PointerCancel, EventType::WindowPointerEnter, EventType::WindowPointerLeave };
        constexpr PointerButton buttons[] = { PointerButton::Primary, PointerButton::Middle, PointerButton::Secondary, PointerButton::Back, PointerButton::Forward };
        if (phase >= 6_u32)
            return;
        const auto source = kind == 1_u32 ? PointerKind::Pen : kind == 2_u32 ? PointerKind::Touch
                                                                             : PointerKind::Mouse;
        auto pressed = PointerButton::None;
        if (phase == 0_u32 || phase == 2_u32)
            pressed = button < 5_u32 ? buttons[button.to_primitive()] : PointerButton::Primary;
        window_.post({ .type = types[phase.to_primitive()], .pointer = id.to_primitive(), .position = { x, y }, .button = pressed, .pointer_kind = source, .modifiers = modifiers(flags) });
    }

    [[wasmto::method]]
    void wheel(double x, double y, double dx, double dy, bool lines, bool discrete, u32 flags) {
        window_.post({ .type = EventType::Wheel, .position = { x, y }, .modifiers = modifiers(flags),
                       .scroll_delta = { dx, dy }, .scroll_unit = lines ? ScrollUnit::Lines : ScrollUnit::Pixels,
                       .scroll_discrete = discrete });
    }

    [[wasmto::method]]
    void focus(bool active) {
        window_.post({ .type = active ? EventType::WindowFocusGained : EventType::WindowFocusLost });
    }

    [[wasmto::method]]
    void key(bool down, String name, u32 flags, bool repeat) {
        const auto key = keyboard_key(name.as_str());
        if (key != Key::Unknown)
            window_.post({ .type = down ? EventType::KeyDown : EventType::KeyUp, .key = key, .modifiers = modifiers(flags), .repeat = repeat });
    }

    [[wasmto::method]]
    void text(String value, bool composing) { window_.text(value.as_str(), composing); }

    [[wasmto::method]]
    auto selection() -> String { return window_.selected_text(); }

    [[wasmto::method]]
    auto draw(double width, double height, u32 pixel_width, u32 pixel_height, double frame_time)
        -> Result<bool, JsError> {
        const Size size { width, height };
        if (window_.size() != size)
            rstd_try(resize(size));
        return window_.draw({ pixel_width.to_primitive(), pixel_height.to_primitive() }, [&]() -> Result<empty, JsError> {
            auto &session = window_.session();
            (void)session.document().poll_animation_events();
            (void)session.motion().poll_events();
            if ((*view_)->status().is_err())
                return Err(JsError(JsValue::error("Vui Gallery composition failed"_str)));
            return Ok(empty {});
        }, Some(Serial(frame_time * 1e6)));
    }

    [[wasmto::method]]
    auto ready() const -> bool { return window_.ready(); }

    [[wasmto::method]]
    auto completion() const -> Result<JsValue, JsError> {
        auto done = rstd_try(window_.completion());
        return Ok(done.into_value());
    }

    [[wasmto::method]]
    auto complete() -> Result<bool, JsError> { return window_.complete(); }

    [[wasmto::method]]
    auto state() -> Result<JsValue, JsError> {
        auto &session = window_.session();
        auto state = JsValue::object();
        auto title = (*view_)->title();
        state.set_property("title"_str, JsValue::string(title.as_str()));
        state.set_property("popup"_str, JsValue::boolean((*view_)->popup_open()));
        state.set_property("cursor"_str, JsValue::string(cursor_name(session.input().pointer_cursor())));
        if (auto request = session.input().text_input_request()) {
            const auto area = request->area;
            auto input = JsValue::object();
            input.set_property("x"_str, JsValue::number(f64(area.x)));
            input.set_property("y"_str, JsValue::number(f64(area.y + area.height)));
            state.set_property("input"_str, input);
        }
        if (auto due = session.advance_schedule().next_tick)
            state.set_property("nextTick"_str, JsValue::number(f64(double(*due) / 1e6)));
        return Ok(rstd::move(state));
    }

    [[wasmto::method]]
    auto close(bool lost) && -> Result<bool, JsError> {
        view_ = None();
        return window_.close(lost);
    }
};
}
