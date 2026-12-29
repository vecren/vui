export module vui.js:editor;
import :engine;
import :native;
import :events;
import vui.compose;
import vecjs;
import vecjs.host;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::js::detail {
namespace {
struct Editor {
    TextEdit edit;
    bool secure;
    cx::FocusRequester focus;

    auto snapshot() const -> TextEditState {
        if (auto *scope = cx::compiler::current()) {
            auto value = cx::require(scope->read(edit.value()));
            return value.value();
        }
        auto value = edit.state();
        cx::require(value.is_ok(), "cannot read TextField state"_str);
        return value.unwrap();
    }
};

auto editor(Engine &vm, const Value &self) -> Editor & {
    return get_handle<Editor>(vm, self, "expected a TextFieldState"_str);
}

void require_action() {
    cx::require(!cx::compiler::current(), "cannot change TextField state while composing"_str);
}

auto unsigned_number(const Value &value, Index fallback = 0) -> Index {
    return value.is_undefined() ? fallback : require_native(vecjs::host::decode_native<u32>(value)).to_primitive();
}

// Selection in JS indexes UTF-16, while TextEdit validates UTF-8 grapheme boundaries.
auto selection_offsets(ref<str> text, TextSelection selection, bool to_bytes) -> TextSelection {
    Index bytes {}, units {};
    auto convert = [&](Index position) {
        if (position < (to_bytes ? units : bytes)) {
            bytes = 0;
            units = 0;
        }
        for (auto scalar : text->get(usize(bytes), text->len()).unwrap()->chars()) {
            if ((to_bytes ? units : bytes) >= position)
                break;
            bytes += Index(scalar.len_utf8().to_primitive());
            units += scalar.to_primitive() > 0xffff ? 2 : 1;
        }
        cx::require((to_bytes ? units : bytes) == position, "invalid text selection offset"_str);
        return to_bytes ? bytes : units;
    };
    return { convert(selection.anchor), convert(selection.cursor) };
}

auto text_property(Engine &vm, const Value &self, slice<Value> args) -> Value {
    auto &field = editor(vm, self);
    if (args.is_empty())
        return vecjs::text(vm.realm, field.snapshot().text.text());
    require_action();
    auto value = require_native(vecjs::host::decode_native<String>(args[usize()]));
    cx::require(field.edit.set_text(value.as_str()).is_ok(), "invalid TextField text"_str);
    return Value::undefined();
}

auto selection_property(Engine &vm, const Value &self, slice<Value> args) -> Value {
    auto &field = editor(vm, self);
    auto state = field.snapshot();
    if (args.is_empty()) {
        auto selection = selection_offsets(state.text.text(), state.selection, false);
        auto object = frozen_record(vm, [&](auto define) {
            define("anchor"_str, Value::number(selection.anchor));
            define("cursor"_str, Value::number(selection.cursor));
        });
        return object.get();
    }
    require_action();
    auto offset = [&](ref<str> property) {
        auto value = vm.field(args[usize()], property);
        return require_native(vecjs::host::decode_native<u32>(value)).to_primitive();
    };
    auto selection = selection_offsets(state.text.text(), { offset("anchor"_str), offset("cursor"_str) }, true);
    cx::require(field.edit.select(selection).is_ok(), "selection must be on grapheme boundaries"_str);
    return Value::undefined();
}

auto handler(const Props &props, cx::CompositionContext &scope, ref<str> property, bool with_text)
    -> cx::OptionalAction<void(const TextEditState &)> {
    auto function = props.get(property);
    if (function.is_undefined())
        return {};
    return [callback = BoundCallback(props, property, rstd::move(function), false, scope), with_text](
               const TextEditState &value) mutable {
        if (!callback.active())
            return;
        auto result = with_text ? callback.invoke({ vecjs::text(callback.realm(), value.text.text()) }) : callback.invoke({});
        if (result.is_err())
            callback.report(result.unwrap_err());
    };
}
}
}

export namespace vui::js::detail {
auto create_text_field_state(Engine &vm, slice<Value> args) -> Value {
    cx::require(args.len() <= usize(2), "createTextFieldState expects initial text and options"_str);
    String initial;
    if (!args.is_empty() && !args[usize()].is_undefined())
        initial = require_native(vecjs::host::decode_native<String>(args[usize()]));
    TextEditOptions options;
    bool secure = false;
    if (args.len() == usize(2) && !args[usize(1)].is_undefined()) {
        Props props { vm.weak.upgrade().unwrap(), vm.pin(args[usize(1)]) };
        options.single_line = !props.boolean("multiline"_str, false);
        secure = props.boolean("secure"_str, false);
        cx::require(!secure || options.single_line, "secure TextField must be single-line"_str);
        options.history_limit = secure ? 0 : unsigned_number(props.get("historyLimit"_str), options.history_limit);
        options.max_utf16_units = unsigned_number(props.get("maxLength"_str));
    }
    auto edit = TextEdit::create(initial.as_str(), options);
    cx::require(edit.is_ok(), "invalid TextField initial text or history limit"_str);
    auto object = vecjs::host::make_handle(vm.realm, Editor { edit.unwrap(), secure, {} });
    handle_property(vm, object, "text"_str, text_property, true);
    handle_property(vm, object, "selection"_str, selection_property, true);
    handle_property(vm, object, "composing"_str, [](Engine &vm, const Value &self, slice<Value>) {
        return Value::boolean(editor(vm, self).snapshot().composing);
    });
    handle_method(vm, object, "requestFocus"_str, 0, [](Engine &vm, const Value &self, slice<Value>) {
        require_action();
        return Value::boolean(editor(vm, self).focus.request_focus().is_ok());
    });
    handle_method(vm, object, "selectAll"_str, 0, [](Engine &vm, const Value &self, slice<Value>) {
        require_action();
        cx::require(editor(vm, self).edit.select_all().is_ok(), "cannot select TextField text"_str);
        return Value::undefined();
    });
    return object.get();
}

}

namespace vui::js {
auto NativeProps::decode(TextFieldBinding *, const vecjs::Value &value) const -> TextFieldBinding {
    auto &field = detail::editor(*props_.engine.get(), value);
    return { field.edit.clone(), field.focus, field.secure };
}

auto NativeProps::text_field(compose::CompositionContext &scope) const -> TextFieldProps {
    auto state = required<TextFieldBinding>("state"_str);
    const bool single = state.model.options().single_line;
    auto submitted = detail::handler(props_, scope, "onSubmit"_str, false);
    const compose::TextFieldInputOptions input {
        .secure = state.secure,
        .propagate_escape = boolean("propagateEscape"_str),
        .obfuscation = boolean("revealPassword"_str) ? TextObfuscationMode::Visible : TextObfuscationMode::Hidden,
        .select_all_on_focus = boolean("selectAllOnFocus"_str),
        .blur_on_submit = boolean("blurOnSubmit"_str),
        .wheel_scroll = !single,
        .submit_on_enter = bool(submitted),
    };
    return { .state = rstd::move(state),
             .label = optional<String>("label"_str).unwrap_or(String {}),
             .placeholder = optional<String>("placeholder"_str).unwrap_or(String {}),
             .read_only = boolean("readOnly"_str),
             .min_lines = detail::unsigned_number(props_.get("minLines"_str), 1),
             .max_lines = detail::unsigned_number(props_.get("maxLines"_str), single ? 1 : 0),
             .input = input,
             .submitted = rstd::move(submitted),
             .edited = detail::handler(props_, scope, "onChange"_str, true),
             .editor_modifier = detail::input_events(props_, scope) };
}
}

namespace vui::js {
auto NativeProps::basic_text_field(compose::CompositionContext &scope, compose::OptionalAction<compose::TextFieldImageAction::Signature> image_pasted) const -> compose::Element {
    namespace cx = compose;
    const auto &props = props_;
    auto field = text_field(scope);
    const bool single = field.state.model.options().single_line;
    auto family = optional<String>("family"_str);
    auto appearance = TextFieldStyle {};
    if (family)
        appearance.format.family = family->as_str();
    appearance.format.size = props.number("size"_str, 16);
    if (has("lineHeight"_str)) {
        const auto height = props.number("lineHeight"_str);
        cx::require(height > 0, "expected a positive line height"_str);
        appearance.format.line_height = Some(Scalar(height));
    }
    appearance.format.wrap = single ? TextWrap::None : TextWrap::WordOrCharacter;
    appearance.text = prop_color(props, "color"_str, appearance.text);
    appearance.placeholder = prop_color(props, "placeholderColor"_str, appearance.placeholder);
    appearance.caret = prop_color(props, "caretColor"_str, appearance.text);
    appearance.composition = appearance.text;
    if (field.label.is_empty())
        field.label = field.placeholder.clone();
    auto options = cx::BasicTextFieldOptions {
        .appearance = rstd::move(appearance),
        .placeholder = rstd::move(field.placeholder),
        .semantic_label = rstd::move(field.label),
        .read_only = field.read_only,
        .min_lines = field.min_lines,
        .max_lines = field.max_lines,
        .submitted = rstd::move(field.submitted),
        .edited = rstd::move(field.edited),
        .image_pasted = rstd::move(image_pasted),
    }
                       .with_input(field.input);
    auto element = cx::basic_text_field(field.state.model, rstd::move(options));
    if (has("onEditMenu"_str)) {
        auto show = detail::Callback(props, "onEditMenu"_str, scope);
        element = cx::on_text_field_menu(rstd::move(element), [show](const TextFieldMenu &menu) {
            show.invoke([&](detail::Engine &vm) {
                return detail::frozen_record(vm, [&](auto define) {
                    define("x"_str, vecjs::Value::number(menu.position.x));
                    define("y"_str, vecjs::Value::number(menu.position.y));
                    auto action = [&](ref<str> name, TextFieldCommand command) {
                        auto fn = detail::host(vm, name, 0, [menu, command](detail::Engine &, slice<vecjs::Value>) {
                            detail::require_action();
                            return vecjs::Value::boolean(menu.choose(command));
                        });
                        define(name, fn.get());
                    };
                    auto cancel = detail::host(vm, "cancel"_str, 0, [menu](detail::Engine &, slice<vecjs::Value>) {
                        detail::require_action();
                        return vecjs::Value::boolean(menu.cancel());
                    });
                    define("cancel"_str, cancel.get());
                    if (menu.copy)
                        action("copy"_str, TextFieldCommand::Copy);
                    if (menu.cut)
                        action("cut"_str, TextFieldCommand::Cut);
                    if (menu.paste)
                        action("paste"_str, TextFieldCommand::Paste);
                    if (menu.select_all)
                        action("selectAll"_str, TextFieldCommand::SelectAll);
                });
            });
        });
    }
    return cx::focus_requester(rstd::move(element), field.state.focus).modifier(field.editor_modifier);
}
}
