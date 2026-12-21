export module vui.js:editor;
import :engine;
import :native;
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
    return value.is_Undefined() ? fallback : require_native(vecjs::host::decode_native<u32>(value)).to_primitive();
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
        return Value::String(name(field.snapshot().text.text()));
    require_action();
    auto value = require_native(vecjs::host::decode_native<String>(args[usize()]));
    cx::require(field.edit.set_text(value.as_str()).is_ok(), "invalid TextField text"_str);
    return {};
}

auto selection_property(Engine &vm, const Value &self, slice<Value> args) -> Value {
    auto &field = editor(vm, self);
    auto state = field.snapshot();
    if (args.is_empty()) {
        auto selection = selection_offsets(state.text.text(), state.selection, false);
        auto object = frozen_record(vm, [&](auto define) {
            define("anchor"_str, Value::Number(selection.anchor));
            define("cursor"_str, Value::Number(selection.cursor));
        });
        return object.value();
    }
    require_action();
    auto offset = [&](ref<str> property) {
        auto value = vm.field(args[usize()], name(property));
        return require_native(vecjs::host::decode_native<u32>(value)).to_primitive();
    };
    auto selection = selection_offsets(state.text.text(), { offset("anchor"_str), offset("cursor"_str) }, true);
    cx::require(field.edit.select(selection).is_ok(), "selection must be on grapheme boundaries"_str);
    return {};
}

auto handler(const Props &props, cx::CompositionContext &scope, ref<str> property, bool with_text)
    -> cx::OptionalAction<void(const TextEditState &)> {
    auto function = props.get(property);
    if (function.is_Undefined())
        return {};
    if (!props.engine.get()->callable(function))
        error(rstd::format("expected a function for {}", property));
    return [owner = props.engine.clone(), callback = props.engine.get()->pin(function), signal = scope.signal(), with_text](
               const TextEditState &value) mutable {
        auto live = signal.upgrade();
        if (!live || live->get()->closed || owner->closed)
            return;
        auto result = with_text
                          ? owner.get()->call_action(callback.value(), { Value::String(name(value.text.text())) })
                          : owner.get()->call_action(callback.value(), {});
        if (result.is_err())
            live->get()->report(result.unwrap_err());
    };
}
}
}

export namespace vui::js::detail {
auto create_text_field_state(Engine &vm, slice<Value> args) -> Value {
    cx::require(args.len() <= usize(2), "createTextFieldState expects initial text and options"_str);
    String initial;
    if (!args.is_empty() && !args[usize()].is_Undefined())
        initial = require_native(vecjs::host::decode_native<String>(args[usize()]));
    TextEditOptions options;
    bool secure = false;
    if (args.len() == usize(2) && !args[usize(1)].is_Undefined()) {
        Props props { vm.weak.upgrade().unwrap(), vm.pin(args[usize(1)]) };
        options.single_line = !props.boolean("multiline"_str, false);
        secure = props.boolean("secure"_str, false);
        cx::require(!secure || options.single_line, "secure TextField must be single-line"_str);
        options.history_limit = secure ? 0 : unsigned_number(props.get("historyLimit"_str), options.history_limit);
        options.max_utf16_units = unsigned_number(props.get("maxLength"_str));
    }
    auto edit = TextEdit::create(initial.as_str(), options);
    cx::require(edit.is_ok(), "invalid TextField initial text or history limit"_str);
    auto object = make_handle(vm, Editor { edit.unwrap(), secure, {} });
    handle_property(vm, object, "text"_str, text_property, true);
    handle_property(vm, object, "selection"_str, selection_property, true);
    handle_property(vm, object, "composing"_str, [](Engine &vm, const Value &self, slice<Value>) {
        return Value::Boolean(editor(vm, self).snapshot().composing);
    });
    handle_method(vm, object, "requestFocus"_str, 0, [](Engine &vm, const Value &self, slice<Value>) {
        require_action();
        return Value::Boolean(editor(vm, self).focus.request_focus().is_ok());
    });
    handle_method(vm, object, "selectAll"_str, 0, [](Engine &vm, const Value &self, slice<Value>) {
        require_action();
        cx::require(editor(vm, self).edit.select_all().is_ok(), "cannot select TextField text"_str);
        return Value {};
    });
    return object.value();
}

auto text_field(const Props &props, cx::CompositionContext &scope) -> cx::Element {
    auto &field = editor(*props.engine.get(), props.get("state"_str));
    const bool single = field.edit.options().single_line;
    NativeProps values(props);
    auto family = values.optional<String>("family"_str);
    auto appearance = TextFieldStyle {};
    if (family)
        appearance.format.family = family->as_str();
    appearance.format.size = props.number("size"_str, 16);
    if (values.has("lineHeight"_str)) {
        const auto height = props.number("lineHeight"_str);
        cx::require(height > 0, "expected a positive line height"_str);
        appearance.format.line_height = Some(Scalar(height));
    }
    appearance.format.wrap = single ? TextWrap::None : TextWrap::WordOrCharacter;
    appearance.text = prop_color(props, "color"_str, appearance.text);
    appearance.placeholder = prop_color(props, "placeholderColor"_str, appearance.placeholder);
    appearance.caret = prop_color(props, "caretColor"_str, appearance.text);
    appearance.composition = appearance.text;
    auto placeholder = values.optional<String>("placeholder"_str).unwrap_or(String {});
    auto label = values.optional<String>("label"_str).unwrap_or(placeholder.clone());
    auto submitted = handler(props, scope, "onSubmit"_str, false);
    const bool submit_on_enter = bool(submitted);
    auto element = cx::basic_text_field(field.edit, {
                                                        .appearance = rstd::move(appearance),
                                                        .placeholder = rstd::move(placeholder),
                                                        .semantic_label = rstd::move(label),
                                                        .read_only = props.boolean("readOnly"_str, false),
                                                        .min_lines = unsigned_number(props.get("minLines"_str), 1),
                                                        .max_lines = unsigned_number(props.get("maxLines"_str), single ? 1 : 0),
                                                        .select_all_on_focus = props.boolean("selectAllOnFocus"_str, false),
                                                        .blur_on_submit = props.boolean("blurOnSubmit"_str, false),
                                                        .submitted = rstd::move(submitted),
                                                        .edited = handler(props, scope, "onChange"_str, true),
                                                        .secure = field.secure,
                                                        .wheel_scroll = !single,
                                                        .submit_on_enter = submit_on_enter,
                                                    });
    return cx::focus_requester(rstd::move(element), field.focus);
}
}
